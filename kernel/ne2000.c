/*
 * ne2000.c - Novell NE2000 ISA Ethernet driver (DP8390 / RTL8019).
 *
 * The NE2000 is a 16-bit ISA card with the National Semiconductor
 * DP8390 NIC chip plus 16 KiB of on-card packet RAM. Software talks
 * to it through 32 contiguous I/O ports (we use base 0x300):
 *
 *   base+0x00..0x0F: DP8390 register file (paged: pages 0..3)
 *   base+0x10..0x17: 16-bit data port (PIO into card RAM)
 *   base+0x1F:       reset port
 *
 * Card RAM is divided into pages of 256 bytes. We use:
 *
 *   page 0x40..0x46:  TX buffer (one MTU's worth: 6 pages = 1.5 KiB)
 *   page 0x46..0x80:  RX ring (~14.5 KiB, ~10 max-size frames)
 *
 * The chip has multiple register sets selected by CR.PS0/PS1:
 *   page 0: normal operation (TX, RX ring pointers, ISR, IMR, ...)
 *   page 1: MAC address (PAR0..5), CURR (write pointer), multicast filter
 *   pages 2/3: diagnostics, mostly unused
 *
 * Receive model: the chip writes incoming frames into a circular
 * "ring" of pages between PSTART and PSTOP, advancing CURR. Software
 * tracks BNRY ("boundary"), the last page it has consumed; the chip
 * stops writing when CURR catches up to BNRY-1 (overflow protection).
 * The IRQ handler walks from BNRY+1 up to CURR, reads each frame's
 * 4-byte header (status, next-page, count low/high), copies the
 * payload via remote DMA, and bumps BNRY.
 *
 * References:
 *   - National Semiconductor DP8390D datasheet
 *   - OSDev wiki "Ne2000" page
 *   - QEMU's hw/net/ne2000.c (the device model we're driving)
 */

#include "types.h"
#include "x86.h"
#include "string.h"
#include "printf.h"
#include "klog.h"
#include "pic.h"
#include "trap.h"
#include "ne2000.h"
#include "net.h"

/* ---- I/O port layout (base = 0x300) ---------------------------- */

#define NE_BASE         0x300
#define NE_IRQ          9            /* QEMU ne2k_isa default; 86Box configurable */

/* Page 0 (CR.PS = 00) registers */
#define NE_CR           (NE_BASE + 0x00)    /* command (all pages) */
#define NE_PSTART       (NE_BASE + 0x01)    /* page start of RX ring */
#define NE_PSTOP        (NE_BASE + 0x02)    /* page stop of RX ring */
#define NE_BNRY         (NE_BASE + 0x03)    /* boundary page (sw read ptr) */
#define NE_TPSR         (NE_BASE + 0x04)    /* TX page start */
#define NE_TBCR0        (NE_BASE + 0x05)    /* TX byte count low */
#define NE_TBCR1        (NE_BASE + 0x06)    /* TX byte count high */
#define NE_ISR          (NE_BASE + 0x07)    /* interrupt status */
#define NE_RSAR0        (NE_BASE + 0x08)    /* remote start address low */
#define NE_RSAR1        (NE_BASE + 0x09)    /* remote start address high */
#define NE_RBCR0        (NE_BASE + 0x0A)    /* remote byte count low */
#define NE_RBCR1        (NE_BASE + 0x0B)    /* remote byte count high */
#define NE_RCR          (NE_BASE + 0x0C)    /* receive config */
#define NE_TCR          (NE_BASE + 0x0D)    /* transmit config */
#define NE_DCR          (NE_BASE + 0x0E)    /* data config */
#define NE_IMR          (NE_BASE + 0x0F)    /* interrupt mask */

/* Page 1 (CR.PS = 01) registers */
#define NE_PAR0         (NE_BASE + 0x01)    /* MAC address byte 0 */
#define NE_CURR         (NE_BASE + 0x07)    /* current page (hw write ptr) */
#define NE_MAR0         (NE_BASE + 0x08)    /* multicast filter byte 0 */

/* Data + reset ports */
#define NE_DATA         (NE_BASE + 0x10)    /* 16-bit DMA data port */
#define NE_RESET        (NE_BASE + 0x1F)

/* CR (command) bit fields */
#define CR_STP          0x01    /* stop                       */
#define CR_STA          0x02    /* start                      */
#define CR_TXP          0x04    /* transmit packet            */
#define CR_RD0          0x08    /* remote DMA: 1 = read       */
#define CR_RD1          0x10    /* remote DMA: 2 = write      */
#define CR_RD2          0x20    /* remote DMA: 4 = abort      */
#define CR_PS0          0x40    /* page select bit 0          */
#define CR_PS1          0x80    /* page select bit 1          */

/* ISR / IMR bits */
#define ISR_PRX         0x01    /* packet received            */
#define ISR_PTX         0x02    /* packet transmitted         */
#define ISR_RXE         0x04    /* receive error              */
#define ISR_TXE         0x08    /* transmit error             */
#define ISR_OVW         0x10    /* receive overflow           */
#define ISR_CNT         0x20    /* counter overflow           */
#define ISR_RDC         0x40    /* remote DMA complete        */
#define ISR_RST         0x80    /* reset (read-only)          */

/* DCR bits */
#define DCR_WTS         0x01    /* word transfer (16-bit)     */
#define DCR_BOS         0x02    /* byte order (0 = little-endian) */
#define DCR_LAS         0x04    /* long address (0 in our case)   */
#define DCR_LS          0x08    /* loopback select (0 = normal)   */
#define DCR_AR          0x10    /* auto-init remote (off)         */
#define DCR_FT0         0x20    /* FIFO threshold bit 0           */
#define DCR_FT1         0x40    /* FIFO threshold bit 1 (8 bytes) */

/* RCR bits */
#define RCR_AB          0x04    /* accept broadcast               */

/* ---- Ring buffer layout (page numbers, 256 bytes each) -------- */

#define TX_PAGE         0x40    /* 6 pages of TX */
#define RX_START        0x46    /* RX ring */
#define RX_STOP         0x80

/* ---- Driver state --------------------------------------------- */

static int   ne_present;
static mac_t ne_mac;
static uint8 ne_next_pkt;       /* next page we expect to consume from RX ring */

/* ---- Low-level helpers ---------------------------------------- */

static void cmd(uint8 c)
{
    outb(NE_CR, c);
}

/* Set up a remote DMA transfer over the card's packet RAM.
 * `addr` is the byte offset within card RAM (0..16K), `nbytes` is
 * the count, `op` is one of CR_RD0 (read) or CR_RD1 (write). */
static void remote_dma_setup(uint16 addr, uint16 nbytes, uint8 op)
{
    outb(NE_RBCR0,  nbytes        & 0xFF);
    outb(NE_RBCR1, (nbytes >> 8)  & 0xFF);
    outb(NE_RSAR0,  addr          & 0xFF);
    outb(NE_RSAR1, (addr   >> 8)  & 0xFF);
    cmd(op | CR_STA);    /* keep STA set; PS = 0 */
}

/* Read N bytes from card RAM via the data port. Word-mode (16-bit)
 * accesses are 2x faster than byte-mode and we configured DCR.WTS=1. */
static void dma_read(void *dst, uint16 nbytes)
{
    uint8 *p = (uint8 *)dst;
    while (nbytes >= 2) {
        uint16 w = inw(NE_DATA);
        p[0] = w & 0xFF;
        p[1] = (w >> 8) & 0xFF;
        p += 2;
        nbytes -= 2;
    }
    if (nbytes > 0) {
        uint16 w = inw(NE_DATA);
        *p = w & 0xFF;
    }
}

static void dma_write(const void *src, uint16 nbytes)
{
    const uint8 *p = (const uint8 *)src;
    while (nbytes >= 2) {
        uint16 w = (uint16)p[0] | ((uint16)p[1] << 8);
        outw(NE_DATA, w);
        p += 2;
        nbytes -= 2;
    }
    if (nbytes > 0)
        outw(NE_DATA, (uint16)*p);
}

/* ---- Init ----------------------------------------------------- */

int ne2000_init(void)
{
    /* Reset: read the reset port, then write back what we read.
     * Wait for ISR.RST to assert (reset complete). */
    uint8 r = inb(NE_RESET);
    outb(NE_RESET, r);

    /* Wait up to ~10ms for reset to finish. */
    for (int i = 0; i < 10000; i++) {
        if (inb(NE_ISR) & ISR_RST)
            break;
        for (volatile int j = 0; j < 100; j++) (void)inb(0x80);
    }
    if (!(inb(NE_ISR) & ISR_RST)) {
        klog("ne2000", "not detected at 0x%x", NE_BASE);
        ne_present = 0;
        return -1;
    }

    /* Initial config sequence (DP8390 datasheet section 11). */
    cmd(CR_STP | CR_RD2);                    /* stop, abort DMA, page 0 */
    outb(NE_DCR, DCR_WTS | DCR_FT1 | DCR_LS);/* 16-bit, FIFO 8B, loopback off */
    outb(NE_RBCR0, 0);
    outb(NE_RBCR1, 0);
    outb(NE_RCR, 0x20);                      /* monitor mode during setup */
    outb(NE_TCR, 0x02);                      /* internal loopback during setup */
    outb(NE_TPSR, TX_PAGE);
    outb(NE_PSTART, RX_START);
    outb(NE_BNRY,   RX_START);
    outb(NE_PSTOP,  RX_STOP);
    outb(NE_ISR, 0xFF);                      /* clear all pending interrupts */
    outb(NE_IMR, 0x00);                      /* mask all interrupts for now */

    /* Read MAC address from card RAM offset 0..11. The PROM
     * duplicates each byte (so reads come back as MAC[0], MAC[0],
     * MAC[1], MAC[1], ...) -- we keep every other byte. */
    cmd(CR_STP | CR_RD2);
    remote_dma_setup(0x0000, 12, CR_RD0);
    uint8 prom[12];
    dma_read(prom, 12);
    for (int i = 0; i < 6; i++)
        ne_mac[i] = prom[i * 2];

    /* Page 1: write MAC and CURR. */
    cmd(CR_STP | CR_RD2 | CR_PS0);
    for (int i = 0; i < 6; i++)
        outb(NE_PAR0 + i, ne_mac[i]);
    outb(NE_CURR, RX_START + 1);
    ne_next_pkt = RX_START + 1;

    /* Back to page 0, real config, start. */
    cmd(CR_STP | CR_RD2);
    outb(NE_ISR, 0xFF);
    outb(NE_IMR, ISR_PRX | ISR_PTX | ISR_RXE | ISR_TXE | ISR_OVW);
    cmd(CR_STA | CR_RD2);                    /* start */
    outb(NE_TCR, 0x00);                      /* normal TX */
    outb(NE_RCR, RCR_AB);                    /* accept broadcast + unicast to us */

    pic_unmask(NE_IRQ);
    ne_present = 1;

    klog("ne2000", "base=0x%x irq=%d mac=%x:%x:%x:%x:%x:%x",
           NE_BASE, NE_IRQ,
           ne_mac[0], ne_mac[1], ne_mac[2],
           ne_mac[3], ne_mac[4], ne_mac[5]);
    return 0;
}

void ne2000_get_mac(mac_t out)
{
    memmove(out, ne_mac, ETH_ALEN);
}

/* ---- Send ----------------------------------------------------- */

int ne2000_send(struct pbuf *p)
{
    if (!ne_present)
        return -1;

    uint16 nbytes = (uint16)p->len;
    if (nbytes < 60) nbytes = 60;            /* min Ethernet frame */

    /* Wait for any previous TX to drain. CR.TXP clears when done. */
    while (inb(NE_CR) & CR_TXP)
        ;

    /* Stage the frame in card RAM via remote DMA write. */
    cmd(CR_STA | CR_RD2);
    outb(NE_ISR, ISR_RDC);                   /* clear "remote DMA complete" */
    remote_dma_setup((uint16)(TX_PAGE * 256), nbytes, CR_RD1);
    dma_write(&p->data[p->head], (uint16)p->len);
    /* If the frame is shorter than 60 bytes, pad with zeros so the
     * total transfer matches our reported length. */
    for (int pad = p->len; pad < nbytes; pad++)
        outw(NE_DATA, 0);

    /* Wait for the remote DMA write to finish. */
    for (int i = 0; i < 10000; i++) {
        if (inb(NE_ISR) & ISR_RDC)
            break;
    }
    outb(NE_ISR, ISR_RDC);

    /* Issue the actual transmit command. */
    outb(NE_TPSR,  TX_PAGE);
    outb(NE_TBCR0, nbytes        & 0xFF);
    outb(NE_TBCR1, (nbytes >> 8) & 0xFF);
    cmd(CR_STA | CR_TXP | CR_RD2);

    /* Wait for TX completion and ACK the ISR bit. On some emulators
     * (86Box), leaving ISR_PTX unacknowledged blocks subsequent RX
     * interrupts. Since TX is fast on emulated hardware, the busy-
     * wait is brief. */
    for (int i = 0; i < 100000; i++) {
        uint8 isr = inb(NE_ISR);
        if (isr & (ISR_PTX | ISR_TXE)) {
            outb(NE_ISR, isr & (ISR_PTX | ISR_TXE));
            break;
        }
    }
    return 0;
}

/* ---- Receive (IRQ) -------------------------------------------- */

/* Each received frame is preceded by a 4-byte header in card RAM:
 *   byte 0: receive status (bit 0 = good packet)
 *   byte 1: page number of next packet
 *   byte 2: byte count low
 *   byte 3: byte count high
 * The byte count includes the 4-byte header itself. */
struct ne_rx_hdr {
    uint8  status;
    uint8  next;
    uint8  count_lo;
    uint8  count_hi;
};

static void rx_one(uint8 page)
{
    struct ne_rx_hdr h;
    uint16 addr = (uint16)page * 256;

    /* Read the 4-byte rx header. */
    remote_dma_setup(addr, 4, CR_RD0);
    dma_read(&h, 4);

    uint16 len = (uint16)h.count_lo | ((uint16)h.count_hi << 8);
    if (len < 4 || len > PBUF_SIZE + 4) {
        /* Garbage -- bump BNRY to next packet and bail. */
        ne_next_pkt = h.next;
        return;
    }
    len -= 4;    /* strip the rx header itself */

    static struct pbuf rx_pbuf;
    pbuf_reset_for_rx(&rx_pbuf);
    rx_pbuf.len = len;

    /* The frame may wrap around the ring boundary. Each ring page
     * is 256 bytes, so the body starts at addr+4. If the body would
     * cross PSTOP it wraps back to PSTART. We just do two DMA reads. */
    uint16 body_addr  = addr + 4;
    uint16 ring_end   = (uint16)RX_STOP * 256;
    uint16 first_part = len;
    if (body_addr + len > ring_end)
        first_part = ring_end - body_addr;

    remote_dma_setup(body_addr, first_part, CR_RD0);
    dma_read(rx_pbuf.data, first_part);
    if (first_part < len) {
        remote_dma_setup((uint16)RX_START * 256, len - first_part, CR_RD0);
        dma_read(rx_pbuf.data + first_part, len - first_part);
    }

    ne_next_pkt = h.next;
    eth_input(&rx_pbuf);
}

void ne2000_intr(void)
{
    if (!ne_present)
        return;

    /* Mask while servicing so we don't recurse on overlapping IRQs. */
    outb(NE_IMR, 0);

    uint8 isr;
    while ((isr = inb(NE_ISR)) != 0) {
        outb(NE_ISR, isr);    /* ack everything we're about to handle */

        if (isr & ISR_OVW) {
            /* Receive ring overflowed -- datasheet section 7 has a
             * 5-step recovery sequence. Simplified: stop, drain TX,
             * reset BNRY, restart with the ring empty. */
            cmd(CR_STP | CR_RD2);
            for (int i = 0; i < 1000; i++) (void)inb(0x80);
            outb(NE_RBCR0, 0);
            outb(NE_RBCR1, 0);
            outb(NE_TCR, 0x02);
            outb(NE_BNRY, RX_START);
            ne_next_pkt = RX_START + 1;
            cmd(CR_STA | CR_RD2 | CR_PS0);
            outb(NE_CURR, RX_START + 1);
            cmd(CR_STA | CR_RD2);
            outb(NE_TCR, 0x00);
            continue;
        }

        if (isr & (ISR_PRX | ISR_RXE)) {
            /* Walk the ring from ne_next_pkt up to CURR. */
            for (;;) {
                cmd(CR_STA | CR_RD2 | CR_PS0);
                uint8 curr = inb(NE_CURR);
                cmd(CR_STA | CR_RD2);
                if (curr == ne_next_pkt)
                    break;
                rx_one(ne_next_pkt);
                /* Move BNRY to one before next packet. The chip
                 * uses BNRY as the "do not write past here" mark,
                 * so it must lag CURR by at least one page. */
                uint8 bnry = ne_next_pkt - 1;
                if (bnry < RX_START)
                    bnry = RX_STOP - 1;
                outb(NE_BNRY, bnry);
            }
        }

        if (isr & (ISR_PTX | ISR_TXE)) {
            /* Nothing to do -- TX is fire-and-forget for now. */
        }
    }

    /* Re-enable. */
    outb(NE_IMR, ISR_PRX | ISR_PTX | ISR_RXE | ISR_TXE | ISR_OVW);
}

