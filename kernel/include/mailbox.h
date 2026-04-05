#pragma once

#include "types.h"

/*
 * BCM2835 Mailbox interface
 *
 * Used to communicate with the VideoCore GPU.
 * Base: 0x2000B880
 *
 * Channels:
 *   0 = Power management
 *   1 = Framebuffer
 *   8 = Property tags (ARM → VC)
 */

#define MBOX_CH_PROP    8   /* Property tags channel */

void     mbox_init(void);
int      mbox_call(uint8 channel, volatile uint32 *buf);
