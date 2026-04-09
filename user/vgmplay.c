/*
 * vgmplay.c - VGM file player for OPL2 (YM3812) and OPL3 (YMF262).
 *
 * VGM is a register-level log format used by chiptune archives like
 * vgmrips.net. Each command is either a chip register write or a
 * "wait N samples" instruction at a fixed 44100 Hz reference rate.
 *
 * Supported commands:
 *   0x5A aa dd  - YM3812 (OPL2) register write
 *   0x5E aa dd  - YMF262 (OPL3) port-0 register write
 *   0x5F aa dd  - YMF262 (OPL3) port-1 register write (second bank)
 * Other chip writes are skipped according to the published opcode
 * argument widths so mixed-chip files don't desync.
 *
 * Both OPL2 and OPL3 share the same physical chip on the SB16 (the
 * YMF262 is OPL2-compatible). The "NEW" bit in bank-1 reg 0x05
 * gates OPL3-specific behaviour: when 1 the chip is 18-channel
 * stereo, when 0 it acts exactly like an OPL2 (9 channels, mono,
 * no per-channel L/R bits in 0xC0+ch). The kernel's opl3 driver
 * lazily inits with NEW=1, so for an OPL2 file we explicitly clear
 * NEW after the lazy init runs — otherwise the OPL2 file's writes
 * to 0xC0+ch wouldn't have the L/R stereo bits set and the channels
 * would be silent. We auto-detect from the YM3812 vs YMF262 clock
 * fields in the VGM header.
 *
 * Timing: we track an absolute deadline in microseconds (anchored
 * to uptime_us at start), advance it by the wait amount of each
 * command, and usleep until we get there. Sample-to-us conversion
 * uses a 1/441 fractional accumulator so there's zero drift over a
 * long song — no 64-bit math, no tick-rate dependence.
 *
 * VGM reference: https://vgmrips.net/wiki/VGM_Specification
 */

#include "ulib.h"

/* Silence all 18 OPL3 channels by clearing key-on bits in both
 * register banks. Used both at normal end-of-song and from the
 * SIGINT handler so Ctrl-C doesn't leave notes hanging. */
static void opl3_silence(void)
{
    for (int ch = 0; ch < 9; ch++) {
        opl3(0xB0 + ch, 0x00);
        opl3(0x1B0 + ch, 0x00);
    }
}

static void on_sigint(int sig)
{
    (void)sig;
    opl3_silence();
    exit(0);
}

/* ---- Buffered byte reader ---------------------------------------- */

static int            fd;
static unsigned char  rbuf[4096];
static int            rpos;
static int            rlen;

static int rd_byte(void)
{
    if (rpos >= rlen) {
        rlen = read(fd, rbuf, sizeof(rbuf));
        rpos = 0;
        if (rlen <= 0) return -1;
    }
    return rbuf[rpos++];
}

static int rd_u16le(void)
{
    int lo = rd_byte();
    int hi = rd_byte();
    return lo | (hi << 8);
}

static unsigned int rd_u32le(void)
{
    unsigned int b0 = (unsigned int)rd_byte();
    unsigned int b1 = (unsigned int)rd_byte();
    unsigned int b2 = (unsigned int)rd_byte();
    unsigned int b3 = (unsigned int)rd_byte();
    return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
}

static void skip_bytes(unsigned int n)
{
    while (n-- > 0)
        (void)rd_byte();
}

/* ---- Sample → microsecond converter ------------------------------ *
 *
 * 1 sample at 44100 Hz = 1000000 / 44100 µs = 10000 / 441 µs.
 * Maintain a (1/441) µs accumulator so the integer division doesn't
 * lose fractional samples over the course of a song. Per call we
 * compute (n * 10000 + carry), divide once, and stash the remainder
 * back into the accumulator.
 */
static unsigned int us_acc;     /* in units of 1/441 µs */

static unsigned int samples_to_us(unsigned int n)
{
    us_acc += n * 10000u;
    unsigned int us = us_acc / 441u;
    us_acc %= 441u;
    return us;
}

/* ---- VGM main loop ----------------------------------------------- */

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: vgmplay file.vgm\n");
        exit(1);
    }

    fd = open(argv[1], O_RDONLY);
    if (fd < 0) {
        printf("vgmplay: cannot open %s\n", argv[1]);
        exit(1);
    }

    /* Catch Ctrl-C so we can run the silence sweep before exiting.
       Without this the kernel default SIGINT handler just exit()s
       and any held notes keep ringing through the OPL3. */
    signal(SIGINT, on_sigint);

    /* Read 0x100 bytes of header — VGM 1.71 uses up to 0xC0, but
       we only care about fields up through the OPL3 clock at 0x5C. */
    unsigned char hdr[0x100];
    for (int i = 0; i < (int)sizeof(hdr); i++) {
        int c = rd_byte();
        if (c < 0) { printf("vgmplay: short header\n"); exit(1); }
        hdr[i] = (unsigned char)c;
    }

    if (hdr[0]!='V' || hdr[1]!='g' || hdr[2]!='m' || hdr[3]!=' ') {
        printf("vgmplay: not a VGM file\n");
        exit(1);
    }

    unsigned int version =
        hdr[8] | (hdr[9]<<8) | (hdr[10]<<16) | (hdr[11]<<24);

    /* For VGM 1.50+ the data offset lives at 0x34 (relative to 0x34
       itself). For pre-1.50 files, data starts at the fixed 0x40. */
    unsigned int data_off_rel =
        hdr[0x34] | (hdr[0x35]<<8) | (hdr[0x36]<<16) | (hdr[0x37]<<24);
    unsigned int data_abs = (version >= 0x150 && data_off_rel != 0)
                                ? 0x34 + data_off_rel
                                : 0x40;

    unsigned int ym3812_clk =
        hdr[0x50] | (hdr[0x51]<<8) | (hdr[0x52]<<16) | (hdr[0x53]<<24);
    unsigned int ymf262_clk =
        hdr[0x5C] | (hdr[0x5D]<<8) | (hdr[0x5E]<<16) | (hdr[0x5F]<<24);

    const char *chip = "(none)";
    if      (ymf262_clk) chip = "OPL3";
    else if (ym3812_clk) chip = "OPL2";

    printf("vgmplay: %s — VGM %x.%02x, %s clk=%u, data @ 0x%x\n",
           argv[1], (version >> 8) & 0xFF, version & 0xFF,
           chip, ymf262_clk ? ymf262_clk : ym3812_clk, data_abs);

    /* For OPL2 files, drop the chip out of OPL3 mode by clearing
       the NEW bit (bank 1 reg 0x05). The first opl3() call will
       lazily run the kernel init which sets NEW=1; the explicit
       clear here puts us back into OPL2-compat mode so per-channel
       writes to 0xC0+ch don't need the OPL3 L/R stereo bits. */
    if (ym3812_clk && !ymf262_clk)
        opl3(0x105, 0x00);

    /* Reposition the buffered reader at the start of the data block. */
    lseek(fd, (int)data_abs, SEEK_SET);
    rpos = rlen = 0;

    /* Anchor the playback clock. `deadline` is the absolute uptime
       at which the next chip write should fire. */
    unsigned int deadline = uptime_us();
    int done = 0;

    while (!done) {
        int cmd = rd_byte();
        if (cmd < 0) break;

        unsigned int wait_samples = 0;

        switch (cmd) {
        case 0x5A: {                            /* OPL2 (YM3812) write */
            int reg = rd_byte();
            int val = rd_byte();
            if (reg < 0 || val < 0) { done = 1; break; }
            opl3(reg, val);                     /* same physical port */
            break;
        }
        case 0x5E: {                            /* OPL3 port 0 write */
            int reg = rd_byte();
            int val = rd_byte();
            if (reg < 0 || val < 0) { done = 1; break; }
            opl3(reg, val);
            break;
        }
        case 0x5F: {                            /* OPL3 port 1 write */
            int reg = rd_byte();
            int val = rd_byte();
            if (reg < 0 || val < 0) { done = 1; break; }
            opl3(reg | 0x100, val);
            break;
        }
        case 0x61:                              /* wait n samples */
            wait_samples = (unsigned int)rd_u16le();
            break;
        case 0x62:                              /* wait 735 (1/60s) */
            wait_samples = 735;
            break;
        case 0x63:                              /* wait 882 (1/50s) */
            wait_samples = 882;
            break;
        case 0x66:                              /* end of sound data */
            done = 1;
            break;
        case 0x67: {                            /* data block, skip */
            (void)rd_byte();                    /* compat marker 0x66 */
            (void)rd_byte();                    /* type */
            unsigned int sz = rd_u32le();
            skip_bytes(sz);
            break;
        }
        default:
            if (cmd >= 0x70 && cmd <= 0x7F) {
                /* short wait: n+1 samples */
                wait_samples = (unsigned int)(cmd - 0x70) + 1;
            } else if (cmd >= 0x80 && cmd <= 0x8F) {
                /* YM2612 PCM byte from data block + wait n samples.
                   We're not playing YM2612, but advance the clock so
                   any interleaved OPL3 writes stay in sync. */
                wait_samples = (unsigned int)(cmd - 0x80);
            } else {
                /* Skip unknown commands by argument width per the spec. */
                int skip = 0;
                if      (cmd >= 0x30 && cmd <= 0x3F) skip = 1;
                else if (cmd >= 0x40 && cmd <= 0x4E) skip = 2;
                else if (cmd >= 0x4F && cmd <= 0x5F) skip = 2;
                else if (cmd >= 0xA0 && cmd <= 0xBF) skip = 2;
                else if (cmd >= 0xC0 && cmd <= 0xDF) skip = 3;
                else if (cmd >= 0xE0 && cmd <= 0xFF) skip = 4;
                /* else: unknown opcode with no defined arg width — we
                   skip nothing and hope it was a single byte. */
                while (skip-- > 0) (void)rd_byte();
            }
            break;
        }

        if (wait_samples > 0) {
            deadline += samples_to_us(wait_samples);
            int wait = (int)(deadline - uptime_us());
            if (wait > 0)
                usleep((unsigned int)wait);
            /* If wait < 0 we're behind schedule — let the deadline
               catch up naturally over the next few commands instead
               of re-anchoring, so the song stays the right length. */
        }
    }

    opl3_silence();

    printf("vgmplay: done\n");
    close(fd);
    return 0;
}
