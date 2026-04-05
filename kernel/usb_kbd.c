/*
 * usb_kbd.c - USB HID keyboard driver (boot protocol)
 *
 * Handles the QEMU raspi0 USB topology:
 *   DWC2 root port → USB hub (LAN9512) → keyboard
 *
 * Enumerates the hub, powers its downstream port, then enumerates
 * the keyboard and polls for keypresses every timer tick.
 */

#include "types.h"
#include "usb.h"
#include "printf.h"
#include "string.h"

extern void consoleintr(int c);

static int kbd_addr;
static int kbd_ep;
static int kbd_mps;
static int kbd_toggle;
static int kbd_ok;
static uint8 kbd_prev[8];

/* HID usage code to ASCII (unshifted) */
static const char hid_to_ascii[128] = {
    [0x04]='a',[0x05]='b',[0x06]='c',[0x07]='d',[0x08]='e',[0x09]='f',
    [0x0A]='g',[0x0B]='h',[0x0C]='i',[0x0D]='j',[0x0E]='k',[0x0F]='l',
    [0x10]='m',[0x11]='n',[0x12]='o',[0x13]='p',[0x14]='q',[0x15]='r',
    [0x16]='s',[0x17]='t',[0x18]='u',[0x19]='v',[0x1A]='w',[0x1B]='x',
    [0x1C]='y',[0x1D]='z',
    [0x1E]='1',[0x1F]='2',[0x20]='3',[0x21]='4',[0x22]='5',[0x23]='6',
    [0x24]='7',[0x25]='8',[0x26]='9',[0x27]='0',
    [0x28]='\n',[0x29]=0x1B,[0x2A]='\b',[0x2B]='\t',[0x2C]=' ',
    [0x2D]='-',[0x2E]='=',[0x2F]='[',[0x30]=']',[0x31]='\\',
    [0x33]=';',[0x34]='\'',[0x35]='`',[0x36]=',',[0x37]='.',[0x38]='/',
};

static const char hid_to_ascii_shift[128] = {
    [0x04]='A',[0x05]='B',[0x06]='C',[0x07]='D',[0x08]='E',[0x09]='F',
    [0x0A]='G',[0x0B]='H',[0x0C]='I',[0x0D]='J',[0x0E]='K',[0x0F]='L',
    [0x10]='M',[0x11]='N',[0x12]='O',[0x13]='P',[0x14]='Q',[0x15]='R',
    [0x16]='S',[0x17]='T',[0x18]='U',[0x19]='V',[0x1A]='W',[0x1B]='X',
    [0x1C]='Y',[0x1D]='Z',
    [0x1E]='!',[0x1F]='@',[0x20]='#',[0x21]='$',[0x22]='%',[0x23]='^',
    [0x24]='&',[0x25]='*',[0x26]='(',[0x27]=')',
    [0x28]='\n',[0x29]=0x1B,[0x2A]='\b',[0x2B]='\t',[0x2C]=' ',
    [0x2D]='_',[0x2E]='+',[0x2F]='{',[0x30]='}',[0x31]='|',
    [0x33]=':',[0x34]='"',[0x35]='~',[0x36]='<',[0x37]='>',[0x38]='?',
};

static int hid_to_char(uint8 code, uint8 modifiers)
{
    if (code == 0 || code >= 128) return 0;
    int ctrl = modifiers & 0x11;
    int shift = modifiers & 0x22;
    if (ctrl && code >= 0x04 && code <= 0x1D)
        return code - 0x04 + 1;
    return shift ? hid_to_ascii_shift[code] : hid_to_ascii[code];
}

/* USB Hub class requests */
#define HUB_REQ_SET_FEATURE    3
#define HUB_REQ_GET_STATUS     0
#define HUB_FEAT_PORT_POWER    8
#define HUB_FEAT_PORT_RESET    4
#define HUB_PORT_CONNECTION    0x0001
#define HUB_PORT_ENABLE        0x0002
#define HUB_PORT_RESET_BIT     0x0010

static uint32 timer_clo_read(void) { return *(volatile uint32 *)0x20003004; }
static void ms_delay(int ms) {
    uint32 t = timer_clo_read();
    while (timer_clo_read() - t < (uint32)ms * 1000) ;
}

/*
 * Enumerate a USB device at addr 0, assign given address.
 * Returns 0 on success, -1 on failure. *out_class = bDeviceClass.
 */
int usb_enumerate(int new_addr, int *out_class)
{
    struct usb_setup setup;
    static uint8 buf[64] __attribute__((aligned(4)));
    memset(buf, 0, 64);

    /* GET_DESCRIPTOR (device, 8 bytes) at address 0 */
    setup.bmRequestType = USB_DIR_IN | USB_TYPE_STANDARD | USB_RECIP_DEVICE;
    setup.bRequest = USB_REQ_GET_DESCRIPTOR;
    setup.wValue = (USB_DESC_DEVICE << 8);
    setup.wIndex = 0;
    setup.wLength = 8;

    int n = dwc2_control_msg(0, &setup, buf, 8);
    if (n < 8) return -1;

    struct usb_device_desc *dd = (struct usb_device_desc *)buf;
    *out_class = dd->bDeviceClass;

    /* SET_ADDRESS */
    setup.bmRequestType = USB_DIR_OUT | USB_TYPE_STANDARD | USB_RECIP_DEVICE;
    setup.bRequest = USB_REQ_SET_ADDRESS;
    setup.wValue = new_addr;
    setup.wIndex = 0;
    setup.wLength = 0;

    if (dwc2_control_msg(0, &setup, NULL, 0) < 0) return -1;
    ms_delay(5);

    /* SET_CONFIGURATION(1) */
    setup.bmRequestType = USB_DIR_OUT | USB_TYPE_STANDARD | USB_RECIP_DEVICE;
    setup.bRequest = USB_REQ_SET_CONFIG;
    setup.wValue = 1;
    setup.wIndex = 0;
    setup.wLength = 0;

    dwc2_control_msg(new_addr, &setup, NULL, 0);
    ms_delay(5);

    return 0;
}

/*
 * Power a hub port and reset it to enable downstream device.
 */
int hub_port_reset(int hub_addr, int port)
{
    struct usb_setup setup;
    static uint8 status_buf[8] __attribute__((aligned(4)));

    /* SET_FEATURE(PORT_POWER) */
    setup.bmRequestType = USB_DIR_OUT | USB_TYPE_CLASS | 0x03; /* class, other (port) */
    setup.bRequest = HUB_REQ_SET_FEATURE;
    setup.wValue = HUB_FEAT_PORT_POWER;
    setup.wIndex = port;
    setup.wLength = 0;
    dwc2_control_msg(hub_addr, &setup, NULL, 0);
    ms_delay(100);

    /* SET_FEATURE(PORT_RESET) */
    setup.wValue = HUB_FEAT_PORT_RESET;
    dwc2_control_msg(hub_addr, &setup, NULL, 0);
    ms_delay(60);

    /* GET_STATUS(port) — check if device connected and enabled */
    setup.bmRequestType = USB_DIR_IN | USB_TYPE_CLASS | 0x03;
    setup.bRequest = HUB_REQ_GET_STATUS;
    setup.wValue = 0;
    setup.wIndex = port;
    setup.wLength = 4;
    memset(status_buf, 0, 8);

    int n = dwc2_control_msg(hub_addr, &setup, status_buf, 4);
    if (n < 4) return -1;

    uint32 st = *(uint32 *)status_buf;
    if (st & HUB_PORT_CONNECTION) {
        printf("usb: hub port %d: device connected (status=%x)\n", port, st);
        return 0;
    }

    return -1;
}

/*
 * Find keyboard endpoint from configuration descriptor.
 */
static int find_kbd_endpoint(int addr)
{
    struct usb_setup setup;
    static uint8 buf[128] __attribute__((aligned(4)));
    memset(buf, 0, 128);

    setup.bmRequestType = USB_DIR_IN | USB_TYPE_STANDARD | USB_RECIP_DEVICE;
    setup.bRequest = USB_REQ_GET_DESCRIPTOR;
    setup.wValue = (USB_DESC_CONFIG << 8);
    setup.wIndex = 0;
    setup.wLength = 128;

    int n = dwc2_control_msg(addr, &setup, buf, 128);
    if (n < 9) return -1;

    int off = 0;
    while (off < n) {
        uint8 dlen = buf[off];
        uint8 dtype = buf[off + 1];
        if (dlen == 0) break;

        if (dtype == USB_DESC_ENDPOINT && dlen >= 7) {
            struct usb_endpoint_desc *ep = (struct usb_endpoint_desc *)&buf[off];
            if ((ep->bEndpointAddress & 0x80) && (ep->bmAttributes & 3) == 3) {
                kbd_ep = ep->bEndpointAddress & 0x0F;
                kbd_mps = ep->wMaxPacketSize;
                if (kbd_mps < 8) kbd_mps = 8;
                return 0;
            }
        }
        off += dlen;
    }
    return -1;
}

void usb_kbd_init(void)
{
    kbd_ok = 0;
    dwc2_init();

    /* Step 1: Enumerate root device (likely a hub) */
    int dev_class = 0;
    if (usb_enumerate(1, &dev_class) < 0) {
        printf("usb_kbd: root device enumeration failed\n");
        return;
    }
    printf("usb_kbd: root device class=%d\n", dev_class);

    if (dev_class == 9) {
        /* It's a hub — power port 1 and reset to get downstream device */
        printf("usb_kbd: hub detected, powering port 1\n");
        if (hub_port_reset(1, 1) < 0) {
            printf("usb_kbd: hub port reset failed\n");
            return;
        }
        ms_delay(20);

        /* Step 2: Enumerate downstream device (keyboard) at address 2 */
        int kbd_class = 0;
        if (usb_enumerate(2, &kbd_class) < 0) {
            printf("usb_kbd: keyboard enumeration failed\n");
            return;
        }
        kbd_addr = 2;
        printf("usb_kbd: downstream device class=%d\n", kbd_class);
    } else {
        /* Direct keyboard (no hub) */
        kbd_addr = 1;
    }

    /* Step 3: Find interrupt IN endpoint */
    if (find_kbd_endpoint(kbd_addr) < 0) {
        printf("usb_kbd: no interrupt IN endpoint found\n");
        return;
    }
    printf("usb_kbd: ep=%d, mps=%d\n", kbd_ep, kbd_mps);

    /* Step 4: Set HID boot protocol */
    struct usb_setup setup;
    setup.bmRequestType = USB_DIR_OUT | USB_TYPE_CLASS | USB_RECIP_INTERFACE;
    setup.bRequest = HID_REQ_SET_PROTOCOL;
    setup.wValue = HID_PROTOCOL_BOOT;
    setup.wIndex = 0;
    setup.wLength = 0;
    dwc2_control_msg(kbd_addr, &setup, NULL, 0);

    kbd_toggle = 0;
    memset(kbd_prev, 0, 8);
    kbd_ok = 1;

    printf("usb_kbd: keyboard ready (addr=%d, ep=%d, mps=%d)\n",
           kbd_addr, kbd_ep, kbd_mps);
}

void usb_kbd_poll(void)
{
    if (!kbd_ok) return;

    static uint8 report[8] __attribute__((aligned(4)));
    int n = dwc2_interrupt_in(kbd_addr, kbd_ep, kbd_mps, report, 8, &kbd_toggle);
    if (n < 8) return;

    uint8 modifiers = report[0];

    for (int i = 2; i < 8; i++) {
        uint8 code = report[i];
        if (code == 0 || code == 1) continue;

        int was_pressed = 0;
        for (int j = 2; j < 8; j++)
            if (kbd_prev[j] == code) { was_pressed = 1; break; }

        if (!was_pressed) {
            /* Arrow keys → ESC sequences for shell history/editing */
            if (code == 0x52) { consoleintr(0x1B); consoleintr('['); consoleintr('A'); }
            else if (code == 0x51) { consoleintr(0x1B); consoleintr('['); consoleintr('B'); }
            else if (code == 0x50) { consoleintr(0x1B); consoleintr('['); consoleintr('C'); }
            else if (code == 0x4F) { consoleintr(0x1B); consoleintr('['); consoleintr('D'); }
            else {
                int c = hid_to_char(code, modifiers);
                if (c) consoleintr(c);
            }
        }
    }

    memcpy(kbd_prev, report, 8);
}
