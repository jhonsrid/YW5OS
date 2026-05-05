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
 * NEW after the lazy init runs -- otherwise the OPL2 file's writes
 * to 0xC0+ch wouldn't have the L/R stereo bits set and the channels
 * would be silent. We auto-detect from the YM3812 vs YMF262 clock
 * fields in the VGM header.
 *
 * Timing: we track an absolute deadline in microseconds (anchored
 * to uptime_us at start), advance it by the wait amount of each
 * command, and usleep until we get there. Sample-to-us conversion
 * uses a 1/441 fractional accumulator so there's zero drift over a
 * long song -- no 64-bit math, no tick-rate dependence.
 *
 * Metadata: VGM 1.50+ files carry a GD3 tag block (track/game/
 * system/composer/ripper) at a header-relative offset; we parse the
 * ASCII subset (most chiptune rips are pure ASCII inside UTF-16LE)
 * and print it on startup along with the total duration.
 *
 * Controls (works on console and telnet via term_getc_nb):
 *   space  pause / unpause
 *   f / F  skip forward 10 s
 *   b / B  skip backward 10 s
 *   q / Q  quit
 *
 * VGM reference: https://vgmrips.net/wiki/VGM_Specification
 */

#include "ulib.h"

/* ---- Globals ----------------------------------------------------- */

static int           fd;
static unsigned char rbuf[4096];
static int           rpos;
static int           rlen;

static unsigned int data_abs;       /* file offset of the data block       */
static unsigned int total_samples;  /* from header 0x18                    */
static unsigned int loop_samples;   /* from header 0x20                    */

/* GD3 strings, ASCII-folded UTF-16. Empty if missing. */
static char track_name [64];
static char game_name  [64];
static char system_name[48];
static char author_name[64];
static char release_date[16];
static char ripper_name[48];

/* Playback state. */
static unsigned int us_acc;        /* fractional µs accumulator (1/441 µs) */
static unsigned int cur_samples;   /* total samples consumed by waits      */
static unsigned int deadline;      /* uptime_us at which next write fires  */

/* Interactive state, set by poll_keys, consumed by main loop. */
static int paused;
static int seek_delta_sec;         /* +10 / -10 / 0 */
static int quit_flag;
static int skip_flag;              /* next song in playlist */
static int prev_flag;              /* previous song in playlist */

/* ---- Buffered byte reader ---------------------------------------- */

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

static unsigned int u32le_at(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) |
           ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

/* ---- Sample → microsecond converter ------------------------------ *
 *
 * 1 sample at 44100 Hz = 1000000 / 44100 µs = 10000 / 441 µs.
 * Maintain a (1/441) µs accumulator so the integer division doesn't
 * lose fractional samples over the course of a song.
 */
static unsigned int samples_to_us(unsigned int n)
{
    us_acc += n * 10000u;
    unsigned int us = us_acc / 441u;
    us_acc %= 441u;
    return us;
}

/* ---- OPL silence + SIGINT handling ------------------------------- */

/* Silence all 18 OPL3 channels by clearing key-on bits in both
 * register banks. Used at end-of-song, on Ctrl-C, on user pause,
 * and on rewind. */
static void opl3_silence(void)
{
    for (int ch = 0; ch < 9; ch++) {
        opl3(0xB0 + ch, 0x00);      /* bank 0: key off */
        opl3(0x1B0 + ch, 0x00);     /* bank 1: key off */
    }
    for (int op = 0; op < 22; op++) {
        opl3(0x40 + op, 0x3F);      /* bank 0: max attenuation */
        opl3(0x140 + op, 0x3F);     /* bank 1: max attenuation */
    }
}

/* ---- Seek-mode chip write indirection ---------------------------- *
 *
 * During fast-forward (forward and backward seeks both walk the
 * stream at I/O speed) we don't want to actually retrigger every
 * note we pass through -- that comes out as a burst of static. We
 * silence the chip first, route every register write through
 * chip_write(), and during seeking_mode the writes that carry the
 * key-on bit (0xB0+ch / 0x1B0+ch) are stashed instead of letting
 * the key-on edge fire. The chip still gets the F-num/block update
 * (key-on bit masked off) so the next real key-on after the seek
 * starts on the right pitch. flush_keyon_pending() then applies
 * the final per-channel value once the new position is reached.
 */
static int           seeking_mode;
static unsigned char keyon_pending_val[18];
static int           keyon_pending_set[18];

static void chip_write(int reg, int val)
{
    if (seeking_mode) {
        int rlow = reg & 0xFF;
        if (rlow >= 0xB0 && rlow <= 0xB8) {
            int bank = (reg & 0x100) ? 1 : 0;
            int idx  = bank * 9 + (rlow - 0xB0);
            keyon_pending_val[idx] = (unsigned char)val;
            keyon_pending_set[idx] = 1;
            opl3(reg, val & ~0x20);   /* keep F-num hi / block, drop key-on */
            return;
        }
    }
    opl3(reg, val);
}

static void flush_keyon_pending(void)
{
    for (int idx = 0; idx < 18; idx++) {
        if (!keyon_pending_set[idx])
            continue;
        int ch   = idx % 9;
        int bank = idx / 9;
        int reg  = (bank ? 0x1B0 : 0xB0) + ch;
        opl3(reg, keyon_pending_val[idx]);
        keyon_pending_set[idx] = 0;
    }
}

static void on_sigint(int sig)
{
    (void)sig;
    opl3_silence();
    exit(0);
}

/* ---- Display ----------------------------------------------------- */

static void fmt_mmss(unsigned int sec, char *out)
{
    sprintf(out, "%d:%02d", (int)(sec / 60), (int)(sec % 60));
}

static void show_progress(void)
{
    /* Throttle redraws by displayed second + paused state so we don't
       repaint the same line ~60x per second. */
    static unsigned int last_disp_sec = 0xFFFFFFFFu;
    static int          last_paused   = -1;
    unsigned int cur_sec = cur_samples / 44100;
    if (cur_sec == last_disp_sec && paused == last_paused)
        return;
    last_disp_sec = cur_sec;
    last_paused   = paused;

    char el[8], to[8];
    fmt_mmss(cur_sec, el);
    fmt_mmss(total_samples / 44100, to);
    printf("\r  %s / %s  [%s]   ",
           el, to, paused ? "paused " : "playing");
    /* ulib stdout doesn't flush on '\n' (and we don't even emit one);
       without an explicit flush, status updates sit in the userspace
       buffer until it fills, so a fresh song's "0:00" line lags by up
       to ~STDIO_BUFSIZ bytes -- nearly a second on a track with no
       other output. */
    fflush(stdout);
}

/* ---- Input polling ----------------------------------------------- */

static void poll_keys(void)
{
    for (;;) {
        int c = term_getc_nb();
        if (c < 0) return;
        switch (c) {
        case ' ':
            paused = !paused;
            if (paused)
                opl3_silence();
            break;
        case 'f': case 'F':
            seek_delta_sec = +10;
            break;
        case 'b': case 'B':
            seek_delta_sec = -10;
            break;
        case 'n': case 'N':
            skip_flag = 1;      /* next song */
            return;
        case 'p': case 'P':
            prev_flag = 1;      /* previous song */
            return;
        case 'q': case 'Q':
            quit_flag = 1;
            return;
        }
    }
}

/* ---- GD3 metadata parser ----------------------------------------- */

/* Read up to dstmax-1 bytes of an ASCII-folded UTF-16LE NUL-terminated
 * string starting at *pos in `buf`, advancing *pos past the trailing
 * U+0000. Always NUL-terminates dst. */
static void gd3_string(const unsigned char *buf, int len, int *pos,
                       char *dst, int dstmax)
{
    int oi = 0;
    while (*pos + 1 < len) {
        unsigned int u16 = (unsigned)buf[*pos] |
                          ((unsigned)buf[*pos + 1] << 8);
        *pos += 2;
        if (u16 == 0)
            break;
        if (dst && oi < dstmax - 1)
            dst[oi++] = (u16 < 0x80) ? (char)u16 : '?';
    }
    if (dst && oi < dstmax)
        dst[oi] = 0;
}

static void parse_gd3(unsigned int gd3_abs)
{
    static unsigned char gd3_buf[4096];

    if (lseek(fd, (int)gd3_abs, SEEK_SET) < 0)
        return;
    int n = read(fd, gd3_buf, sizeof(gd3_buf));
    if (n < 12)
        return;
    if (gd3_buf[0]!='G' || gd3_buf[1]!='d' ||
        gd3_buf[2]!='3' || gd3_buf[3]!=' ')
        return;
    /* Header: 4 magic + 4 version + 4 length. Strings start at +12. */
    int pos = 12;

    /* String order is fixed by the spec: track EN, track JP, game EN,
       game JP, system EN, system JP, author EN, author JP, date,
       ripper, notes. We keep the EN versions and a couple of extras,
       and hand the unused JP slots a NULL dst so they get skipped. */
    gd3_string(gd3_buf, n, &pos, track_name,  sizeof(track_name));
    gd3_string(gd3_buf, n, &pos, NULL, 0);              /* track JP */
    gd3_string(gd3_buf, n, &pos, game_name,   sizeof(game_name));
    gd3_string(gd3_buf, n, &pos, NULL, 0);              /* game JP */
    gd3_string(gd3_buf, n, &pos, system_name, sizeof(system_name));
    gd3_string(gd3_buf, n, &pos, NULL, 0);              /* system JP */
    gd3_string(gd3_buf, n, &pos, author_name, sizeof(author_name));
    gd3_string(gd3_buf, n, &pos, NULL, 0);              /* author JP */
    gd3_string(gd3_buf, n, &pos, release_date, sizeof(release_date));
    gd3_string(gd3_buf, n, &pos, ripper_name, sizeof(ripper_name));
    /* notes ignored */
}

/* ---- VGM stream stepping ----------------------------------------- */

/* Process one VGM command. Returns 0 normally, -1 on end-of-stream
 * (either EOF or the explicit 0x66 end marker). On a wait command,
 * sets *out_wait to the number of samples to wait -- the caller
 * decides whether to actually sleep (normal playback) or just
 * accumulate the count (fast-forward seek). */
static int step_one(unsigned int *out_wait)
{
    *out_wait = 0;

    int cmd = rd_byte();
    if (cmd < 0) return -1;

    switch (cmd) {
    case 0x5A: {                            /* OPL2 (YM3812) write */
        int reg = rd_byte();
        int val = rd_byte();
        if (reg < 0 || val < 0) return -1;
        chip_write(reg, val);               /* same physical port */
        break;
    }
    case 0x5E: {                            /* OPL3 port 0 write */
        int reg = rd_byte();
        int val = rd_byte();
        if (reg < 0 || val < 0) return -1;
        chip_write(reg, val);
        break;
    }
    case 0x5F: {                            /* OPL3 port 1 write */
        int reg = rd_byte();
        int val = rd_byte();
        if (reg < 0 || val < 0) return -1;
        chip_write(reg | 0x100, val);
        break;
    }
    case 0x61:                              /* wait n samples */
        *out_wait = (unsigned int)rd_u16le();
        break;
    case 0x62:                              /* wait 735 (1/60s) */
        *out_wait = 735;
        break;
    case 0x63:                              /* wait 882 (1/50s) */
        *out_wait = 882;
        break;
    case 0x66:                              /* end of sound data */
        return -1;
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
            *out_wait = (unsigned int)(cmd - 0x70) + 1;
        } else if (cmd >= 0x80 && cmd <= 0x8F) {
            /* YM2612 PCM byte from data block + wait n samples.
               We're not playing YM2612, but advance the clock so
               any interleaved OPL3 writes stay in sync. */
            *out_wait = (unsigned int)(cmd - 0x80);
        } else {
            /* Skip unknown commands by argument width per the spec. */
            int skip = 0;
            if      (cmd >= 0x30 && cmd <= 0x3F) skip = 1;
            else if (cmd >= 0x40 && cmd <= 0x4E) skip = 2;
            else if (cmd >= 0x4F && cmd <= 0x5F) skip = 2;
            else if (cmd >= 0xA0 && cmd <= 0xBF) skip = 2;
            else if (cmd >= 0xC0 && cmd <= 0xDF) skip = 3;
            else if (cmd >= 0xE0 && cmd <= 0xFF) skip = 4;
            /* else: unknown opcode with no defined arg width -- we
               skip nothing and hope it was a single byte. */
            while (skip-- > 0) (void)rd_byte();
        }
        break;
    }
    return 0;
}

/* ---- Seek -------------------------------------------------------- *
 *
 * VGM is a stateful register-write stream -- there's no audio buffer
 * to slide around in, only a chip whose state evolves command-by-
 * command. Seek forward by replaying the stream without sleeping
 * until we hit the new sample target. Seek backward by restarting
 * from data_abs and fast-forwarding to the new target. The chip
 * arrives at exactly the state it would have had on a real playback
 * to that position, because every register write up to that point
 * is reapplied in order.
 */

static void seek_forward(unsigned int delta_samples)
{
    unsigned int target = cur_samples + delta_samples;
    if (total_samples > 0 && target > total_samples)
        target = total_samples;

    /* Silence any currently-held notes and enter seek mode so the
       walk doesn't audibly retrigger every note we pass through. */
    opl3_silence();
    for (int i = 0; i < 18; i++) keyon_pending_set[i] = 0;
    seeking_mode = 1;

    while (cur_samples < target) {
        unsigned int ws = 0;
        if (step_one(&ws) < 0)
            break;
        cur_samples += ws;
    }

    seeking_mode = 0;
    flush_keyon_pending();
}

static void seek_backward(unsigned int delta_samples)
{
    unsigned int target = (cur_samples > delta_samples)
                              ? cur_samples - delta_samples
                              : 0;

    if (lseek(fd, (int)data_abs, SEEK_SET) < 0)
        return;
    rpos = rlen = 0;
    us_acc = 0;
    cur_samples = 0;
    opl3_silence();
    for (int i = 0; i < 18; i++) keyon_pending_set[i] = 0;
    seeking_mode = 1;

    while (cur_samples < target) {
        unsigned int ws = 0;
        if (step_one(&ws) < 0)
            break;
        cur_samples += ws;
    }

    seeking_mode = 0;
    flush_keyon_pending();
}

/* ---- main -------------------------------------------------------- */

/* Play one VGM file. Returns: 0=finished, 1=skip next, -1=skip prev, 2=quit */
static int play_one(const char *path, const char *display_name)
{
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        printf("vgmplay: cannot open %s\n", path);
        return 0;
    }

    /* Reset playback state. */
    rpos = rlen = 0;
    us_acc = 0;
    cur_samples = 0;
    paused = 0;
    seek_delta_sec = 0;
    skip_flag = 0;
    prev_flag = 0;
    track_name[0] = game_name[0] = system_name[0] = 0;
    author_name[0] = release_date[0] = ripper_name[0] = 0;

    unsigned char hdr[0x100];
    for (int i = 0; i < (int)sizeof(hdr); i++) {
        int c = rd_byte();
        if (c < 0) { close(fd); return 0; }
        hdr[i] = (unsigned char)c;
    }

    if (hdr[0]!='V' || hdr[1]!='g' || hdr[2]!='m' || hdr[3]!=' ') {
        close(fd);
        return 0;
    }

    unsigned int version       = u32le_at(hdr + 0x08);
    unsigned int gd3_off_rel   = u32le_at(hdr + 0x14);
    total_samples              = u32le_at(hdr + 0x18);
    loop_samples               = u32le_at(hdr + 0x20);
    (void)loop_samples;

    unsigned int data_off_rel  = u32le_at(hdr + 0x34);
    data_abs = (version >= 0x150 && data_off_rel != 0)
                   ? 0x34 + data_off_rel
                   : 0x40;

    unsigned int ym3812_clk    = u32le_at(hdr + 0x50);
    unsigned int ymf262_clk    = u32le_at(hdr + 0x5C);

    const char *chip = "(none)";
    if      (ymf262_clk) chip = "OPL3";
    else if (ym3812_clk) chip = "OPL2";

    if (gd3_off_rel != 0)
        parse_gd3(0x14 + gd3_off_rel);

    /* Banner. */
    printf("\nvgmplay: %s\n",
           track_name[0] ? track_name : display_name);
    if (game_name[0])
        printf("         %s\n", game_name);
    if (author_name[0])
        printf("         by %s\n", author_name);
    char dur[8];
    fmt_mmss(total_samples / 44100, dur);
    printf("         %s, %s, %s\n", chip, dur, display_name);
    printf("         [space=pause f/b=seek n/p=next/prev q=quit]\n");

    if (ym3812_clk && !ymf262_clk)
        opl3(0x105, 0x00);

    lseek(fd, (int)data_abs, SEEK_SET);
    rpos = rlen = 0;

    deadline = uptime_us();

    /* Paint the initial "0:00 / m:ss [playing]" status before the
       main loop spins. Otherwise the first show_progress() doesn't
       fire until step_one() returns a non-zero wait, which lags
       behind whatever stretch of zero-wait register-writes opens
       the file -- often a noticeable fraction of a second. */
    show_progress();

    while (!quit_flag && !skip_flag && !prev_flag) {
        poll_keys();

        if (paused) {
            while (paused && !quit_flag && !skip_flag && !prev_flag
                   && seek_delta_sec == 0) {
                show_progress();
                usleep(50000);
                poll_keys();
            }
            if (quit_flag || skip_flag || prev_flag) break;
            deadline = uptime_us();
        }

        if (seek_delta_sec != 0) {
            if (seek_delta_sec > 0)
                seek_forward((unsigned int)seek_delta_sec * 44100u);
            else
                seek_backward((unsigned int)(-seek_delta_sec) * 44100u);
            seek_delta_sec = 0;
            deadline = uptime_us();
            show_progress();
            continue;
        }

        unsigned int ws = 0;
        if (step_one(&ws) < 0) break;
        cur_samples += ws;

        if (ws == 0) continue;

        deadline += samples_to_us(ws);
        int wait_us = (int)(deadline - uptime_us());
        while (wait_us > 0) {
            unsigned int chunk = (wait_us > 50000) ? 50000u
                                                   : (unsigned int)wait_us;
            usleep(chunk);
            poll_keys();
            if (quit_flag || skip_flag || prev_flag || paused || seek_delta_sec != 0)
                break;
            wait_us = (int)(deadline - uptime_us());
        }
        show_progress();
    }

    opl3_silence();
    close(fd);

    if (quit_flag) return 2;
    if (prev_flag) return -1;
    if (skip_flag) return 1;
    return 0;  /* song finished naturally */
}

/* ---- Playlist / directory scanner -------------------------------- */

#define MAX_SONGS 2048
#define MAX_PATH  256

static char (*playlist)[MAX_PATH];  /* malloc'd array */
static int  nsongs;

static int ends_with_vgm(const char *name)
{
    int len = strlen(name);
    if (len < 4) return 0;
    return (name[len-4] == '.' &&
            (name[len-3] == 'v' || name[len-3] == 'V') &&
            (name[len-2] == 'g' || name[len-2] == 'G') &&
            (name[len-1] == 'm' || name[len-1] == 'M'));
}

static void scan_dir(const char *dirpath)
{
    int dfd = open(dirpath, O_RDONLY);
    if (dfd < 0) return;

    struct dirent de;
    while (read(dfd, &de, sizeof(de)) == sizeof(de)) {
        if (de.inum == 0) continue;
        if (de.name[0] == '.') continue;

        char path[MAX_PATH];
        snprintf(path, MAX_PATH, "%s/%s", dirpath, de.name);

        struct stat st;
        if (stat(path, &st) < 0) continue;

        if (st.type == T_DIR) {
            scan_dir(path);
        } else if (ends_with_vgm(de.name) && nsongs < MAX_SONGS) {
            memmove(playlist[nsongs], path, strlen(path) + 1);
            nsongs++;
        }
    }
    close(dfd);
}

static void shuffle(void)
{
    unsigned int seed = uptime_us() ^ (unsigned int)getpid();
    for (int i = nsongs - 1; i > 0; i--) {
        seed = seed * 1103515245u + 12345u;
        int j = (int)((seed >> 16) % (unsigned int)(i + 1));
        char tmp[MAX_PATH];
        memmove(tmp, playlist[i], MAX_PATH);
        memmove(playlist[i], playlist[j], MAX_PATH);
        memmove(playlist[j], tmp, MAX_PATH);
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: vgmplay <file.vgm | directory>\n");
        exit(1);
    }

    signal(SIGINT, on_sigint);
    term_init();

    struct stat st;

    /* Check if argument is a directory. */
    if (stat(argv[1], &st) < 0) {
        printf("vgmplay: cannot stat %s\n", argv[1]);
        exit(1);
    }

    if (st.type == T_DIR) {
        /* Directory mode: scan for .vgm files, shuffle, play all. */
        playlist = malloc(MAX_SONGS * MAX_PATH);
        if (!playlist) {
            printf("vgmplay: out of memory\n");
            exit(1);
        }
        nsongs = 0;
        scan_dir(argv[1]);
        if (nsongs == 0) {
            printf("vgmplay: no .vgm files found in %s\n", argv[1]);
            exit(1);
        }
        shuffle();
        printf("vgmplay: %d songs from %s (shuffled)\n", nsongs, argv[1]);

        int idx = 0;
        while (idx >= 0 && idx < nsongs) {
            int r = play_one(playlist[idx], playlist[idx]);
            if (r == 2) break;           /* quit */
            if (r == -1) {               /* previous */
                if (idx > 0) idx--;
            } else {
                idx++;                   /* next or finished */
            }
        }
        printf("\nvgmplay: playlist done\n");
    } else {
        /* Single file mode. */
        play_one(argv[1], argv[1]);
    }

    return 0;
}
