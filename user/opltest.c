/*
 * opltest.c - Sound Blaster 16 OPL3 (Yamaha YMF262) test.
 *
 * Programs a single 2-operator FM voice on channel 0 with a soft
 * "electric piano" patch and plays a one-octave C-major scale,
 * holding each note for ~250 ms with a short gap between notes.
 *
 * The kernel exposes one syscall, opl3(reg, val), which writes a
 * single OPL3 register. Bit 8 of `reg` selects the second register
 * bank (OPL3-only); the kernel does the chip init lazily on the
 * first call. See kernel/opl3.c for the low-level driver.
 *
 * OPL3 register summary (per operator, indexed by op_off below):
 *   0x20+op : tremolo/vibrato/sustain/KSR/multiplier
 *   0x40+op : key scale level | total level (volume, 0=loudest)
 *   0x60+op : attack | decay
 *   0x80+op : sustain level | release
 *   0xE0+op : waveform select
 *
 * Per channel:
 *   0xA0+ch : F-number low 8 bits
 *   0xB0+ch : key-on | block (octave) | F-number high 2 bits
 *   0xC0+ch : feedback | algorithm | output enable (L/R)
 *
 * Channel 0 in 2-op mode uses operator slots 0 and 3.
 */

#include "ulib.h"

/* F-numbers for one octave at block 4 (≈ 4th piano octave). The
 * formula is F = freq_hz * 2^(20-block) / 49716. */
static const int fnums[12] = {
    0x16B, /* C  */  0x181, /* C# */  0x198, /* D  */  0x1B0, /* D# */
    0x1CA, /* E  */  0x1E5, /* F  */  0x202, /* F# */  0x220, /* G  */
    0x241, /* G# */  0x263, /* A  */  0x287, /* A# */  0x2AE  /* B  */
};

/* Indices into fnums[] for a one-octave C-major scale + top C. */
static const int scale[8] = { 0, 2, 4, 5, 7, 9, 11, 0 /* top C */ };

static void program_voice(void)
{
    /* Operator 0 (modulator), operator 3 (carrier). */
    int mod = 0, car = 3;

    /* Multiplier 1, no KSR/sustain/vibrato/tremolo. */
    opl3(0x20 + mod, 0x01);
    opl3(0x20 + car, 0x01);

    /* Total level: modulator quiet (0x10 = -16/63 dB), carrier full. */
    opl3(0x40 + mod, 0x10);
    opl3(0x40 + car, 0x00);

    /* Attack 15 (fastest), decay 4 — quick onset, mild fade. */
    opl3(0x60 + mod, 0xF4);
    opl3(0x60 + car, 0xF4);

    /* Sustain level 2, release 7 — long-ish tail. */
    opl3(0x80 + mod, 0x27);
    opl3(0x80 + car, 0x27);

    /* Sine waveform on both. */
    opl3(0xE0 + mod, 0x00);
    opl3(0xE0 + car, 0x00);

    /* Feedback 4, FM algorithm (bit 0 = 0), L+R outputs enabled
       (bits 4 and 5 — required for OPL3 stereo). */
    opl3(0xC0 + 0, 0x38);
}

static void note_on(int ch, int fnum, int block)
{
    opl3(0xA0 + ch, fnum & 0xFF);
    opl3(0xB0 + ch, (1 << 5) | ((block & 7) << 2) | ((fnum >> 8) & 3));
}

static void note_off(int ch)
{
    /* Clear the key-on bit; envelope releases naturally. */
    opl3(0xB0 + ch, 0x00);
}

/* Crude millisecond busy-wait via uptime_us. The kernel only
 * offers second-granularity sleep(); for ~250 ms notes we spin. */
static void delay_ms(int ms)
{
    unsigned int target = uptime_us() + (unsigned int)ms * 1000;
    while ((int)(uptime_us() - target) < 0)
        ;
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    printf("opltest: programming 2-op FM voice on channel 0\n");
    program_voice();

    printf("opltest: C-major scale, block 4\n");
    for (int i = 0; i < 8; i++) {
        int fnum = fnums[scale[i]];
        int block = (i == 7) ? 5 : 4;   /* top C up an octave */
        note_on(0, fnum, block);
        delay_ms(250);
        note_off(0);
        delay_ms(50);
    }

    /* Final C-major chord: C, E, G on channels 0, 1, 2. */
    printf("opltest: C-major chord\n");
    /* Channels 1 and 2 share the same operator/channel layout but
       use slot pairs (1,4) and (2,5) — programming each just means
       repeating the per-operator writes with the right offsets. */
    for (int c = 1; c <= 2; c++) {
        int mod = c, car = c + 3;
        opl3(0x20 + mod, 0x01); opl3(0x20 + car, 0x01);
        opl3(0x40 + mod, 0x10); opl3(0x40 + car, 0x00);
        opl3(0x60 + mod, 0xF4); opl3(0x60 + car, 0xF4);
        opl3(0x80 + mod, 0x27); opl3(0x80 + car, 0x27);
        opl3(0xE0 + mod, 0x00); opl3(0xE0 + car, 0x00);
        opl3(0xC0 + c, 0x38);
    }
    note_on(0, fnums[0], 4);   /* C */
    note_on(1, fnums[4], 4);   /* E */
    note_on(2, fnums[7], 4);   /* G */
    delay_ms(1000);
    note_off(0);
    note_off(1);
    note_off(2);

    printf("opltest: done\n");
    return 0;
}
