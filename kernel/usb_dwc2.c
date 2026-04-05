/*
 * usb_dwc2.c - DesignWare Core DWC2 USB Host Controller driver
 *
 * Minimal polling-based driver for QEMU's BCM2835 DWC2 emulation.
 * Supports control transfers (EP0) and interrupt IN transfers (for HID).
 * Uses PIO (slave) mode — no DMA.
 */

#include "types.h"
#include "usb.h"
#include "printf.h"
#include "string.h"

/* Microsecond delay using BCM2835 system timer */
#define TIMER_CLO (*(volatile uint32 *)0x20003004)

static void udelay(uint32 us)
{
    uint32 start = TIMER_CLO;
    while (TIMER_CLO - start < us)
        ;
}

static void mdelay(uint32 ms)
{
    udelay(ms * 1000);
}

/*
 * Read HPRT safely — mask out W1C bits so we don't accidentally clear them.
 */
static uint32 hprt_read(void)
{
    return HPRT & ~HPRT_W1C_MASK;
}

/*
 * dwc2_init - Initialize the DWC2 controller in host mode.
 */
void dwc2_init(void)
{
    /* Wait for AHB idle */
    int timeout = 100000;
    while (!(GRSTCTL & GRSTCTL_AHBIDLE) && timeout--)
        ;

    /* Core soft reset */
    GRSTCTL = GRSTCTL_CSRST;
    timeout = 100000;
    while ((GRSTCTL & GRSTCTL_CSRST) && timeout--)
        ;
    mdelay(100);

    /* Configure AHB: enable DMA mode and global interrupts */
    GAHBCFG = (1 << 5) | GAHBCFG_GLBL_INTR_EN;  /* DMAEn | GlblIntrEn */

    /* Configure USB: force host mode, UTMI+ */
    GUSBCFG = GUSBCFG_FORCE_HOST;
    mdelay(50);  /* Wait for mode switch */

    /* Configure host: FS/LS only */
    HCFG = (HCFG & ~3) | 1;  /* FS/LS PHY clock = 48MHz */

    /* Configure FIFO sizes (in 32-bit words) */
    GRXFSIZ = 256;                      /* RX FIFO: 1024 bytes */
    GNPTXFSIZ = (256 << 16) | 256;     /* Non-periodic TX: offset 256, size 256 words */
    HPTXFSIZ = (128 << 16) | 512;      /* Periodic TX: offset 512, size 128 words */

    /* Flush all FIFOs */
    GRSTCTL = (0x10 << 6) | (1 << 5);  /* Flush all TX FIFOs */
    timeout = 10000;
    while ((GRSTCTL & (1 << 5)) && timeout--)
        ;
    GRSTCTL = (1 << 4);  /* Flush RX FIFO */
    timeout = 10000;
    while ((GRSTCTL & (1 << 4)) && timeout--)
        ;

    /* Power the port */
    uint32 hprt = hprt_read();
    if (!(hprt & HPRT_PWR)) {
        HPRT = hprt | HPRT_PWR;
        mdelay(50);
    }

    /* Wait for device connection */
    timeout = 1000;
    while (!(HPRT & HPRT_CONN_STS) && timeout--) {
        mdelay(10);
    }
    if (timeout <= 0) {
        printf("usb: no device connected\n");
        return;
    }

    /* Clear connection detected flag */
    HPRT = hprt_read() | HPRT_CONN_DET;

    /* Reset the port */
    HPRT = hprt_read() | HPRT_RST;
    mdelay(60);
    HPRT = hprt_read() & ~HPRT_RST;
    mdelay(20);

    /* Clear enable change flag */
    HPRT = hprt_read() | HPRT_ENA_CHNG;

    uint32 speed = (HPRT & HPRT_SPD_MASK) >> 17;
    const char *speed_str = speed == 0 ? "HS" : speed == 1 ? "FS" : "LS";
    printf("usb: port reset, device connected (%s)\n", speed_str);

    /* Enable channel interrupts */
    GINTMSK = GINTSTS_HCINT | GINTSTS_RXFLVL;
}

/*
 * Wait for channel completion. Returns HCINT status bits.
 */
static uint32 channel_wait(int ch)
{
    int timeout = 500000;
    while (timeout--) {
        uint32 intr = HCINT(ch);
        if (intr & (HCINT_XFERCOMPL | HCINT_CHHLTD | HCINT_STALL |
                    HCINT_XACTERR | HCINT_BBLERR | HCINT_NAK))
            return intr;
    }
    return 0;
}

/*
 * dwc2_control_msg - Execute a control transfer (SETUP + DATA + STATUS).
 *                    Returns bytes transferred, or -1 on error.
 */
/* Aligned DMA buffers */
static struct usb_setup setup_dma __attribute__((aligned(4)));

int dwc2_control_msg(int addr, struct usb_setup *setup, void *data, int len)
{
    int ch = 0;
    int mps = (addr == 0) ? 8 : 64;

    /* Copy setup to DMA-aligned buffer */
    memcpy(&setup_dma, setup, 8);
    int is_in = setup->bmRequestType & USB_DIR_IN;
    uint32 speed = (HPRT & HPRT_SPD_MASK) >> 17;
    uint32 lsdev = (speed == 2) ? HCCHAR_LSDEV : 0;

    /* --- SETUP stage --- */
    HCINT(ch) = 0xFFFFFFFF;
    HCINTMSK(ch) = HCINT_XFERCOMPL | HCINT_CHHLTD | HCINT_NAK |
                   HCINT_STALL | HCINT_XACTERR | HCINT_ACK;

    HCCHAR(ch) = (mps << HCCHAR_MPS_SHIFT) |
                 (0 << HCCHAR_EPNUM_SHIFT) |
                 HCCHAR_EPTYPE_CTRL |
                 (addr << HCCHAR_DEVADDR_SHIFT) |
                 lsdev;

    HCTSIZ(ch) = (8 << HCTSIZ_XFERSIZE_SHIFT) |
                 (1 << HCTSIZ_PKTCNT_SHIFT) |
                 HCTSIZ_PID_SETUP;

    /* DMA mode: point HCDMA at the aligned setup packet buffer */
    HCDMA(ch) = (uint32)&setup_dma;

    HCCHAR(ch) = (mps << HCCHAR_MPS_SHIFT) |
                 (0 << HCCHAR_EPNUM_SHIFT) |
                 HCCHAR_EPTYPE_CTRL |
                 (addr << HCCHAR_DEVADDR_SHIFT) |
                 lsdev |
                 HCCHAR_CHEN;

    uint32 intr = channel_wait(ch);
    HCINT(ch) = intr;
    if (!(intr & (HCINT_XFERCOMPL | HCINT_ACK))) {
        /* Retry with NAK */
        if (intr & HCINT_NAK) {
            mdelay(1);
        }
        return -1;
    }
    mdelay(1);

    /* --- DATA stage (if any) --- */
    int transferred = 0;
    if (len > 0 && data) {
        HCINT(ch) = 0xFFFFFFFF;

        uint32 dir = is_in ? HCCHAR_EPDIR_IN : 0;
        int pktcnt = (len + mps - 1) / mps;
        HCTSIZ(ch) = (len << HCTSIZ_XFERSIZE_SHIFT) |
                     (pktcnt << HCTSIZ_PKTCNT_SHIFT) |
                     HCTSIZ_PID_DATA1;

        HCDMA(ch) = (uint32)data;

        HCCHAR(ch) = (mps << HCCHAR_MPS_SHIFT) |
                     (0 << HCCHAR_EPNUM_SHIFT) |
                     HCCHAR_EPTYPE_CTRL | dir |
                     (addr << HCCHAR_DEVADDR_SHIFT) |
                     lsdev |
                     HCCHAR_CHEN;

        intr = channel_wait(ch);
        HCINT(ch) = intr;

        if (intr & (HCINT_XFERCOMPL | HCINT_ACK)) {
            /* In DMA mode, data was transferred to/from the buffer directly */
            transferred = len - (HCTSIZ(ch) & 0x7FFFF);  /* Remaining bytes */
            if (transferred < 0) transferred = len;
        }
        mdelay(1);
    }

    /* --- STATUS stage --- */
    static uint8 status_buf[64] __attribute__((aligned(4)));
    HCINT(ch) = 0xFFFFFFFF;

    uint32 status_dir = is_in ? 0 : HCCHAR_EPDIR_IN;
    HCTSIZ(ch) = (0 << HCTSIZ_XFERSIZE_SHIFT) |
                 (1 << HCTSIZ_PKTCNT_SHIFT) |
                 HCTSIZ_PID_DATA1;

    HCDMA(ch) = (uint32)status_buf;

    HCCHAR(ch) = (mps << HCCHAR_MPS_SHIFT) |
                 (0 << HCCHAR_EPNUM_SHIFT) |
                 HCCHAR_EPTYPE_CTRL | status_dir |
                 (addr << HCCHAR_DEVADDR_SHIFT) |
                 lsdev |
                 HCCHAR_CHEN;

    intr = channel_wait(ch);
    HCINT(ch) = intr;
    mdelay(1);

    return transferred;
}

/*
 * dwc2_isochronous_out - Execute one isochronous OUT transfer.
 *                        Returns 0 on success, -1 on error.
 *                        Uses channel 2.
 */
int dwc2_isochronous_out(int addr, int ep, int mps, void *buf, int len)
{
    int ch = 2;
    uint32 speed = (HPRT & HPRT_SPD_MASK) >> 17;
    uint32 lsdev = (speed == 2) ? HCCHAR_LSDEV : 0;

    HCINT(ch) = 0xFFFFFFFF;
    HCINTMSK(ch) = HCINT_XFERCOMPL | HCINT_CHHLTD |
                   HCINT_XACTERR | HCINT_ACK;

    /* Schedule for the next frame based on current frame parity */
    uint32 oddfrm = (HFNUM & 1) ? 0 : HCCHAR_ODDFRM;

    HCTSIZ(ch) = (len << HCTSIZ_XFERSIZE_SHIFT) |
                 (1 << HCTSIZ_PKTCNT_SHIFT) |
                 HCTSIZ_PID_DATA0;

    HCDMA(ch) = (uint32)buf;

    HCCHAR(ch) = (mps << HCCHAR_MPS_SHIFT) |
                 (ep << HCCHAR_EPNUM_SHIFT) |
                 HCCHAR_EPTYPE_ISOC |
                 (addr << HCCHAR_DEVADDR_SHIFT) |
                 lsdev | oddfrm |
                 HCCHAR_CHEN;

    uint32 intr = channel_wait(ch);
    HCINT(ch) = intr;

    if (intr & (HCINT_XFERCOMPL | HCINT_ACK))
        return 0;

    return -1;
}

/*
 * dwc2_interrupt_in - Execute one interrupt IN transfer.
 *                     Returns bytes received (0 if NAK), or -1 on error.
 *                     toggle is updated for DATA0/DATA1 alternation.
 */
int dwc2_interrupt_in(int addr, int ep, int mps, void *buf, int len, int *toggle)
{
    int ch = 1;
    uint32 speed = (HPRT & HPRT_SPD_MASK) >> 17;
    uint32 lsdev = (speed == 2) ? HCCHAR_LSDEV : 0;

    HCINT(ch) = 0xFFFFFFFF;
    HCINTMSK(ch) = HCINT_XFERCOMPL | HCINT_CHHLTD | HCINT_NAK |
                   HCINT_STALL | HCINT_XACTERR | HCINT_ACK;

    HCCHAR(ch) = (mps << HCCHAR_MPS_SHIFT) |
                 (ep << HCCHAR_EPNUM_SHIFT) |
                 HCCHAR_EPDIR_IN |
                 HCCHAR_EPTYPE_INTR |
                 (addr << HCCHAR_DEVADDR_SHIFT) |
                 lsdev;

    uint32 pid = (*toggle) ? HCTSIZ_PID_DATA1 : HCTSIZ_PID_DATA0;
    HCTSIZ(ch) = (len << HCTSIZ_XFERSIZE_SHIFT) |
                 (1 << HCTSIZ_PKTCNT_SHIFT) |
                 pid;

    HCDMA(ch) = (uint32)buf;

    HCCHAR(ch) = (mps << HCCHAR_MPS_SHIFT) |
                 (ep << HCCHAR_EPNUM_SHIFT) |
                 HCCHAR_EPDIR_IN |
                 HCCHAR_EPTYPE_INTR |
                 (addr << HCCHAR_DEVADDR_SHIFT) |
                 lsdev |
                 HCCHAR_CHEN;

    uint32 intr = channel_wait(ch);
    HCINT(ch) = intr;

    if (intr & HCINT_NAK)
        return 0;

    if (intr & (HCINT_XFERCOMPL | HCINT_ACK)) {
        int n = len - (HCTSIZ(ch) & 0x7FFFF);
        *toggle ^= 1;
        return n > 0 ? n : len;
    }

    return -1;
}
