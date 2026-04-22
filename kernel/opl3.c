/*
 * opl3.c - Yamaha OPL3 (YMF262) FM synthesizer driver.
 *
 * The SB16 has an OPL3 onboard, accessed through ISA I/O ports
 * 0x388/0x389 (bank 0) and 0x38A/0x38B (bank 1, OPL3-only).
 * Each register write is two outb's: one to the index port, one
 * to the matching data port.
 *
 * On real OPL2 hardware you had to wait 6 cycles after the index
 * write and 35 cycles after the data write; on a Pentium-class
 * CPU those constraints are met by the I/O bus latency itself,
 * but we still poke port 0x80 a few times defensively for the
 * benefit of accurate emulators (86Box).
 *
 * The chip is initialised lazily on first use: all 512 registers
 * cleared, then NEW=1 written to bank-1 reg 0x05 to switch the
 * chip into OPL3 (18-channel stereo) mode.
 */

#include "types.h"
#include "x86.h"
#include "opl3.h"

#define OPL_REG_BANK0   0x388
#define OPL_DATA_BANK0  0x389
#define OPL_REG_BANK1   0x38A
#define OPL_DATA_BANK1  0x38B

static int opl3_initted;

static void opl3_delay(void)
{
    for (int i = 0; i < 6; i++)
        (void)inb(0x80);
}

void opl3_write(int reg, int val)
{
    if (reg & 0x100) {
        outb(OPL_REG_BANK1, (uint8)(reg & 0xFF));
        opl3_delay();
        outb(OPL_DATA_BANK1, (uint8)(val & 0xFF));
    } else {
        outb(OPL_REG_BANK0, (uint8)(reg & 0xFF));
        opl3_delay();
        outb(OPL_DATA_BANK0, (uint8)(val & 0xFF));
    }
    opl3_delay();
}

void opl3_init(void)
{
    /* Wipe both register banks. */
    for (int i = 0; i < 256; i++)
        opl3_write(i, 0);
    for (int i = 0; i < 256; i++)
        opl3_write(i | 0x100, 0);

    /* NEW=1 enables OPL3 mode (18 channels, stereo, 4-op support).
       Without this we'd be a plain OPL2. */
    opl3_write(0x105, 0x01);

    opl3_initted = 1;
}

int opl3_is_initted(void)
{
    return opl3_initted;
}

/* Key off every voice. Called from exit() so that long-release pad
 * sounds don't hang after the process that triggered them dies —
 * with a slow-release envelope the hardware would otherwise sustain
 * the last-keyed notes until another program keyed them off.
 *
 * Bank 0 channels 0..8 use reg 0xB0+ch; bank 1 channels 0..8 use
 * reg 0x1B0+ch. Writing 0 clears the key-on bit. */
void opl3_silence(void)
{
    if (!opl3_initted)
        return;
    for (int ch = 0; ch < 9; ch++) {
        opl3_write(0xB0  + ch, 0);
        opl3_write(0x1B0 + ch, 0);
    }
}
