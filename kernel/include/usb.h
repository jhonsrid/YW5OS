#pragma once

#include "types.h"

/*
 * DWC2 OTG USB controller registers (BCM2835, base 0x20980000)
 */
#define USB_BASE    0x20980000
#define USB_REG(off) (*(volatile uint32 *)(USB_BASE + (off)))

/* Core global registers */
#define GOTGCTL     USB_REG(0x000)
#define GOTGINT     USB_REG(0x004)
#define GAHBCFG     USB_REG(0x008)
#define GUSBCFG     USB_REG(0x00C)
#define GRSTCTL     USB_REG(0x010)
#define GINTSTS     USB_REG(0x014)
#define GINTMSK     USB_REG(0x018)
#define GRXSTSR     USB_REG(0x01C)
#define GRXSTSP     USB_REG(0x020)
#define GRXFSIZ     USB_REG(0x024)
#define GNPTXFSIZ   USB_REG(0x028)
#define GNPTXSTS    USB_REG(0x02C)
#define HPTXFSIZ    USB_REG(0x100)

/* Host-mode registers */
#define HCFG        USB_REG(0x400)
#define HFIR        USB_REG(0x404)
#define HFNUM       USB_REG(0x408)
#define HPTXSTS2    USB_REG(0x410)
#define HAINT       USB_REG(0x414)
#define HAINTMSK    USB_REG(0x418)
#define HFNUM       USB_REG(0x408)
#define HPRT        USB_REG(0x440)

/* Host channel registers (channel n) */
#define HCCHAR(n)   USB_REG(0x500 + (n) * 0x20)
#define HCSPLT(n)   USB_REG(0x504 + (n) * 0x20)
#define HCINT(n)    USB_REG(0x508 + (n) * 0x20)
#define HCINTMSK(n) USB_REG(0x50C + (n) * 0x20)
#define HCTSIZ(n)   USB_REG(0x510 + (n) * 0x20)
#define HCDMA(n)    USB_REG(0x514 + (n) * 0x20)

/* Data FIFO access (one per channel, 4KB apart) */
#define USB_FIFO(n) USB_REG(0x1000 + (n) * 0x1000)

/* GAHBCFG bits */
#define GAHBCFG_GLBL_INTR_EN  (1 << 0)

/* GUSBCFG bits */
#define GUSBCFG_FORCE_HOST     (1 << 29)
#define GUSBCFG_PHYIF_16BIT    (1 << 3)

/* GRSTCTL bits */
#define GRSTCTL_CSRST          (1 << 0)
#define GRSTCTL_AHBIDLE        (1 << 31)

/* GINTSTS / GINTMSK bits */
#define GINTSTS_CURMODE_HOST   (1 << 0)
#define GINTSTS_SOF            (1 << 3)
#define GINTSTS_RXFLVL         (1 << 4)
#define GINTSTS_NPTXFE         (1 << 5)
#define GINTSTS_HPRTINT        (1 << 24)
#define GINTSTS_HCINT          (1 << 25)

/* HPRT bits (careful: bits 1,2,3,5 are W1C) */
#define HPRT_CONN_STS          (1 << 0)
#define HPRT_CONN_DET          (1 << 1)   /* W1C */
#define HPRT_ENA               (1 << 2)   /* W1C */
#define HPRT_ENA_CHNG          (1 << 3)   /* W1C */
#define HPRT_OVR_CURR_CHNG     (1 << 5)   /* W1C */
#define HPRT_RST               (1 << 8)
#define HPRT_PWR               (1 << 12)
#define HPRT_SPD_MASK          (3 << 17)
#define HPRT_SPD_HS            (0 << 17)
#define HPRT_SPD_FS            (1 << 17)
#define HPRT_SPD_LS            (2 << 17)
#define HPRT_W1C_MASK          (HPRT_CONN_DET | HPRT_ENA | HPRT_ENA_CHNG | HPRT_OVR_CURR_CHNG)

/* HCCHAR bits */
#define HCCHAR_MPS_SHIFT       0
#define HCCHAR_EPNUM_SHIFT     11
#define HCCHAR_EPDIR_IN        (1 << 15)
#define HCCHAR_LSDEV           (1 << 17)
#define HCCHAR_EPTYPE_CTRL     (0 << 18)
#define HCCHAR_EPTYPE_ISOC     (1 << 18)
#define HCCHAR_EPTYPE_BULK     (2 << 18)
#define HCCHAR_EPTYPE_INTR     (3 << 18)
#define HCCHAR_ODDFRM          (1 << 29)
#define HCCHAR_DEVADDR_SHIFT   22
#define HCCHAR_CHEN            (1 << 31)
#define HCCHAR_CHDIS           (1 << 30)

/* HCTSIZ bits */
#define HCTSIZ_XFERSIZE_SHIFT  0
#define HCTSIZ_PKTCNT_SHIFT    19
#define HCTSIZ_PID_DATA0       (0 << 29)
#define HCTSIZ_PID_DATA1       (2 << 29)
#define HCTSIZ_PID_DATA2       (1 << 29)
#define HCTSIZ_PID_SETUP       (3 << 29)

/* HCINT bits */
#define HCINT_XFERCOMPL        (1 << 0)
#define HCINT_CHHLTD           (1 << 1)
#define HCINT_AHBERR           (1 << 2)
#define HCINT_STALL            (1 << 3)
#define HCINT_NAK              (1 << 4)
#define HCINT_ACK              (1 << 5)
#define HCINT_XACTERR          (1 << 7)
#define HCINT_BBLERR           (1 << 8)
#define HCINT_DATATGLERR       (1 << 10)

/* USB standard request types */
#define USB_DIR_IN             0x80
#define USB_DIR_OUT            0x00
#define USB_TYPE_STANDARD      0x00
#define USB_TYPE_CLASS         0x20
#define USB_RECIP_DEVICE       0x00
#define USB_RECIP_INTERFACE    0x01

/* USB standard requests */
#define USB_REQ_GET_DESCRIPTOR 6
#define USB_REQ_SET_ADDRESS    5
#define USB_REQ_SET_CONFIG     9
#define USB_REQ_SET_INTERFACE  11

/* USB descriptor types */
#define USB_DESC_DEVICE        1
#define USB_DESC_CONFIG        2
#define USB_DESC_INTERFACE     4
#define USB_DESC_ENDPOINT      5

/* HID class requests */
#define HID_REQ_SET_PROTOCOL   0x0B
#define HID_PROTOCOL_BOOT      0

/* USB device descriptor */
struct usb_device_desc {
    uint8  bLength;
    uint8  bDescriptorType;
    uint16 bcdUSB;
    uint8  bDeviceClass;
    uint8  bDeviceSubClass;
    uint8  bDeviceProtocol;
    uint8  bMaxPacketSize0;
    uint16 idVendor;
    uint16 idProduct;
    uint16 bcdDevice;
    uint8  iManufacturer;
    uint8  iProduct;
    uint8  iSerialNumber;
    uint8  bNumConfigurations;
} __attribute__((packed));

/* USB configuration descriptor (header) */
struct usb_config_desc {
    uint8  bLength;
    uint8  bDescriptorType;
    uint16 wTotalLength;
    uint8  bNumInterfaces;
    uint8  bConfigurationValue;
    uint8  iConfiguration;
    uint8  bmAttributes;
    uint8  bMaxPower;
} __attribute__((packed));

/* USB interface descriptor */
struct usb_interface_desc {
    uint8  bLength;
    uint8  bDescriptorType;
    uint8  bInterfaceNumber;
    uint8  bAlternateSetting;
    uint8  bNumEndpoints;
    uint8  bInterfaceClass;
    uint8  bInterfaceSubClass;
    uint8  bInterfaceProtocol;
    uint8  iInterface;
} __attribute__((packed));

/* USB endpoint descriptor */
struct usb_endpoint_desc {
    uint8  bLength;
    uint8  bDescriptorType;
    uint8  bEndpointAddress;
    uint8  bmAttributes;
    uint16 wMaxPacketSize;
    uint8  bInterval;
} __attribute__((packed));

/* USB SETUP packet */
struct usb_setup {
    uint8  bmRequestType;
    uint8  bRequest;
    uint16 wValue;
    uint16 wIndex;
    uint16 wLength;
} __attribute__((packed));

/* USB Audio Class */
#define USB_CLASS_AUDIO        0x01
#define USB_SUBCLASS_STREAMING 0x02

/* DWC2 driver functions */
void dwc2_init(void);
int  dwc2_control_msg(int addr, struct usb_setup *setup, void *data, int len);
int  dwc2_interrupt_in(int addr, int ep, int mps, void *buf, int len, int *toggle);
int  dwc2_isochronous_out(int addr, int ep, int mps, void *buf, int len);

/* Shared USB enumeration helpers (defined in usb_kbd.c) */
int  usb_enumerate(int new_addr, int *out_class);
int  hub_port_reset(int hub_addr, int port);

/* USB keyboard functions */
void usb_kbd_init(void);
void usb_kbd_poll(void);

/* USB audio functions */
void usb_audio_init(void);
void audio_timer_irq(void);
