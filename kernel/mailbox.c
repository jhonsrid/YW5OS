/*
 * mailbox.c - BCM2835 Mailbox driver
 *
 * The mailbox is a simple FIFO used to exchange messages with the GPU.
 * We write the address of a 16-byte-aligned buffer (ORed with channel)
 * and read back the response.
 */

#include "types.h"
#include "mailbox.h"

#define PBASE       0x20000000

#define MBOX_READ   (*(volatile uint32 *)(PBASE + 0x0000B880))
#define MBOX_STATUS (*(volatile uint32 *)(PBASE + 0x0000B898))
#define MBOX_WRITE  (*(volatile uint32 *)(PBASE + 0x0000B8A0))

#define MBOX_FULL   0x80000000
#define MBOX_EMPTY  0x40000000

void mbox_init(void)
{
    /* Nothing to initialize — mailbox is always available */
}

/*
 * mbox_call - Send a message buffer on the given channel and wait for reply.
 *             buf must be 16-byte aligned.
 *             Returns 0 on success, -1 on failure.
 */
int mbox_call(uint8 channel, volatile uint32 *buf)
{
    uint32 addr = ((uint32)buf & ~0xF) | (channel & 0xF);

    /* Wait until mailbox is not full */
    while (MBOX_STATUS & MBOX_FULL)
        ;

    /* Write address + channel */
    MBOX_WRITE = addr;

    /* Wait for response */
    for (;;) {
        while (MBOX_STATUS & MBOX_EMPTY)
            ;
        uint32 data = MBOX_READ;
        if ((data & 0xF) == channel)
            return (buf[1] == 0x80000000) ? 0 : -1;
    }
}
