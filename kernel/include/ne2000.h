#pragma once

#include "types.h"
#include "net.h"

/* Probe + init. Returns 0 on success, -1 if no card found at the
 * configured I/O base. After this returns 0, ne2000_get_mac() and
 * ne2000_send() are usable and IRQs are unmasked at the PIC. */
int  ne2000_init(void);

/* Copy the card's PROM-read MAC address into `out`. */
void ne2000_get_mac(mac_t out);

/* Send a single Ethernet frame. p->head/p->len describe the frame
 * including the 14-byte ethernet header -- the driver does not add
 * any framing. Blocks (briefly) if a previous TX is still in flight.
 * Returns 0 on success, -1 if the card is not present. */
int  ne2000_send(struct pbuf *p);

/* IRQ handler -- called from kernel/trap.c when the NE2000's IRQ
 * fires. Walks the receive ring, hands each frame to eth_input(),
 * acks the chip's ISR. */
void ne2000_intr(void);
