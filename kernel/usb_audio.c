/*
 * usb_audio.c - USB Audio Class 1.0 output driver
 *
 * Enumerates a USB audio device (QEMU's usb-audio), activates its
 * isochronous OUT endpoint, and streams PCM data from a ring buffer.
 *
 * Audio format: 48 kHz, 16-bit signed little-endian, stereo.
 * One USB packet = 48 samples x 4 bytes = 192 bytes per 1ms frame.
 *
 * The OS timer tick (10ms) drains complete packets from the ring
 * buffer.  Userspace writes PCM samples to /dev/audio.  QEMU's
 * audio backend handles internal buffering and rate control.
 */

#include "types.h"
#include "usb.h"
#include "fs.h"
#include "file.h"
#include "proc.h"
#include "printf.h"
#include "string.h"

/* Microsecond delay using BCM2835 system timer */
#define TIMER_CLO (*(volatile uint32 *)0x20003004)
static void ms_delay(int ms) {
    uint32 t = TIMER_CLO;
    while (TIMER_CLO - t < (uint32)ms * 1000) ;
}

/* Audio device state */
static int audio_addr;      /* USB device address */
static int audio_ep;        /* Isochronous OUT endpoint number */
static int audio_mps;       /* Max packet size (192 for 48kHz stereo 16-bit) */
static int audio_ok;        /* Device initialized and streaming */

/* Ring buffer: ~200ms at 48kHz stereo 16-bit */
#define AUDIO_PKT_SIZE  192
#define AUDIO_BUF_PKTS  200
#define AUDIO_BUF_SIZE  (AUDIO_PKT_SIZE * AUDIO_BUF_PKTS)

static uint8 audio_ring[AUDIO_BUF_SIZE] __attribute__((aligned(4)));
static volatile uint32 audio_wpos;  /* Next byte to write (userspace) */
static volatile uint32 audio_rpos;  /* Next byte to read  (poll) */

/* Temporary DMA-aligned packet buffer */
static uint8 pkt_buf[AUDIO_PKT_SIZE] __attribute__((aligned(4)));

/*
 * Find the audio streaming isochronous OUT endpoint from config descriptor.
 * Returns 0 on success, -1 if not found.
 */
static int find_audio_endpoint(int addr)
{
    struct usb_setup setup;
    static uint8 buf[256] __attribute__((aligned(4)));
    memset(buf, 0, 256);

    setup.bmRequestType = USB_DIR_IN | USB_TYPE_STANDARD | USB_RECIP_DEVICE;
    setup.bRequest = USB_REQ_GET_DESCRIPTOR;
    setup.wValue = (USB_DESC_CONFIG << 8);
    setup.wIndex = 0;
    setup.wLength = 256;

    int n = dwc2_control_msg(addr, &setup, buf, 256);
    if (n < 9) return -1;

    struct usb_config_desc *cfg = (struct usb_config_desc *)buf;
    int total = cfg->wTotalLength;
    if (total > n) total = n;

    /* Walk descriptors looking for audio streaming interface + isoc OUT EP */
    int in_audio_stream = 0;
    int off = 0;
    while (off < total) {
        uint8 dlen = buf[off];
        uint8 dtype = buf[off + 1];
        if (dlen == 0) break;

        if (dtype == USB_DESC_INTERFACE && dlen >= 9) {
            struct usb_interface_desc *iface = (struct usb_interface_desc *)&buf[off];
            if (iface->bInterfaceClass == USB_CLASS_AUDIO &&
                iface->bInterfaceSubClass == USB_SUBCLASS_STREAMING &&
                iface->bAlternateSetting == 1) {
                in_audio_stream = 1;
            } else {
                in_audio_stream = 0;
            }
        }

        if (in_audio_stream && dtype == USB_DESC_ENDPOINT && dlen >= 7) {
            struct usb_endpoint_desc *ep = (struct usb_endpoint_desc *)&buf[off];
            if (!(ep->bEndpointAddress & 0x80) &&
                (ep->bmAttributes & 0x03) == 0x01) {
                audio_ep = ep->bEndpointAddress & 0x0F;
                audio_mps = ep->wMaxPacketSize;
                if (audio_mps > AUDIO_PKT_SIZE)
                    audio_mps = AUDIO_PKT_SIZE;
                return 0;
            }
        }
        off += dlen;
    }
    return -1;
}

/*
 * audio_send_packets - Drain ready packets from ring buffer to USB.
 *                      Sends up to max_pkts packets.  Returns count sent.
 */
static int audio_send_packets(int max_pkts)
{
    int sent = 0;
    while (sent < max_pkts) {
        uint32 avail = audio_wpos - audio_rpos;
        if (avail < (uint32)audio_mps)
            break;

        uint32 off = audio_rpos % AUDIO_BUF_SIZE;
        if (off + audio_mps <= AUDIO_BUF_SIZE) {
            memcpy(pkt_buf, &audio_ring[off], audio_mps);
        } else {
            uint32 first = AUDIO_BUF_SIZE - off;
            memcpy(pkt_buf, &audio_ring[off], first);
            memcpy(pkt_buf + first, audio_ring, audio_mps - first);
        }
        dwc2_isochronous_out(audio_addr, audio_ep, audio_mps,
                             pkt_buf, audio_mps);
        audio_rpos += audio_mps;
        sent++;
    }
    return sent;
}

/*
 * usb_audio_init - Find and initialize USB audio device.
 *
 * Called after usb_kbd_init().  The hub is at address 1, keyboard at
 * address 2.  We try hub ports 2-4 looking for an audio device.
 */
void usb_audio_init(void)
{
    audio_ok = 0;

    /* Try hub ports 2-4 for an audio device */
    int port;
    for (port = 2; port <= 4; port++) {
        if (hub_port_reset(1, port) == 0) {
            ms_delay(20);
            break;
        }
    }
    if (port > 4) {
        printf("usb_audio: no device on hub ports 2-4\n");
        return;
    }

    /* Enumerate at address 3 */
    int dev_class = 0;
    if (usb_enumerate(3, &dev_class) < 0) {
        printf("usb_audio: enumeration failed\n");
        return;
    }
    audio_addr = 3;
    printf("usb_audio: device at addr %d, class=%d\n", audio_addr, dev_class);

    /* Parse config descriptor to find the isoc OUT endpoint */
    if (find_audio_endpoint(audio_addr) < 0) {
        printf("usb_audio: no isochronous OUT endpoint found\n");
        return;
    }
    printf("usb_audio: ep=%d, mps=%d\n", audio_ep, audio_mps);

    /* SET_INTERFACE: activate alternate setting 1 on interface 1 */
    struct usb_setup setup;
    setup.bmRequestType = USB_DIR_OUT | USB_TYPE_STANDARD | USB_RECIP_INTERFACE;
    setup.bRequest = USB_REQ_SET_INTERFACE;
    setup.wValue = 1;   /* alt setting 1 (active streaming) */
    setup.wIndex = 1;   /* interface 1 (audio streaming) */
    setup.wLength = 0;

    if (dwc2_control_msg(audio_addr, &setup, NULL, 0) < 0) {
        printf("usb_audio: SET_INTERFACE failed\n");
        return;
    }

    audio_wpos = 0;
    audio_rpos = 0;
    audio_ok = 1;

    printf("usb_audio: ready (48kHz 16-bit stereo, %d bytes/pkt)\n", audio_mps);
}

/*
 * audio_timer_irq - Called from the OS timer tick (10ms).
 *
 * Sends up to 10 packets paced ~1ms apart using the hardware timer
 * counter.  This matches the USB full-speed frame rate and avoids
 * bursty delivery that causes audio glitches.
 */
void audio_timer_irq(void)
{
    if (!audio_ok) return;

    uint32 start = TIMER_CLO;
    int sent = 0;

    for (int i = 0; i < 10; i++) {
        uint32 avail = audio_wpos - audio_rpos;
        if (avail < (uint32)audio_mps)
            break;

        /* Wait until ~1ms since last packet */
        if (i > 0) {
            uint32 target = (uint32)i * 1000;
            while (TIMER_CLO - start < target)
                ;
        }

        uint32 off = audio_rpos % AUDIO_BUF_SIZE;
        if (off + audio_mps <= AUDIO_BUF_SIZE) {
            memcpy(pkt_buf, &audio_ring[off], audio_mps);
        } else {
            uint32 first = AUDIO_BUF_SIZE - off;
            memcpy(pkt_buf, &audio_ring[off], first);
            memcpy(pkt_buf + first, audio_ring, audio_mps - first);
        }
        dwc2_isochronous_out(audio_addr, audio_ep, audio_mps,
                             pkt_buf, audio_mps);
        audio_rpos += audio_mps;
        sent++;
    }

    if (sent > 0)
        wakeup((void *)&audio_rpos);
}

/*
 * audiowrite - Write PCM data to the audio ring buffer.
 *              Blocks when the buffer is full.
 *
 * The timer tick drains packets at real-time rate (10 per 10ms).
 * The ring buffer acts as a natural throttle — when it fills up,
 * the writer sleeps until the timer drains enough space.  This
 * paces output at exactly the playback rate.
 */
static int audiowrite(int user, char *src, int n)
{
    (void)user;
    if (!audio_ok) return -1;

    int written = 0;
    while (written < n) {
        uint32 used = audio_wpos - audio_rpos;
        uint32 space = AUDIO_BUF_SIZE - used;
        if (space == 0) {
            sleep((void *)&audio_rpos);
            if (curproc->killed) return -1;
            continue;
        }

        int chunk = n - written;
        if ((uint32)chunk > space) chunk = space;

        uint32 off = audio_wpos % AUDIO_BUF_SIZE;
        if (off + chunk <= AUDIO_BUF_SIZE) {
            memcpy(&audio_ring[off], src + written, chunk);
        } else {
            uint32 first = AUDIO_BUF_SIZE - off;
            memcpy(&audio_ring[off], src + written, first);
            memcpy(audio_ring, src + written + first, chunk - first);
        }
        audio_wpos += chunk;
        written += chunk;
    }
    return written;
}

static int audioread(int user, char *dst, int n)
{
    (void)user; (void)dst; (void)n;
    return 0;  /* Audio output only — read returns EOF */
}

/*
 * audioinit - Register /dev/audio device.
 */
void audioinit(void)
{
    devsw[DEV_AUDIO].read = audioread;
    devsw[DEV_AUDIO].write = audiowrite;
}
