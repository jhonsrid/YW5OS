/*
 * play.c - Interactive WAV file player
 *
 * Usage: play file.wav
 *
 * Reads a 16-bit stereo PCM WAV file and writes samples to /dev/audio.
 * /dev/audio runs at 44.1kHz (the SB16's native rate). For files at
 * other rates, performs nearest-neighbor resampling (just index math,
 * no multiplies per sample).
 *
 * Controls (poll non-blocking on the console between audio chunks):
 *   space  - play/pause toggle
 *   f      - forward 10 seconds
 *   b      - back 10 seconds
 *   q      - quit
 *
 * Status line at the bottom of the screen shows MM:SS / MM:SS and
 * the current play/pause state, refreshed in place via \r so the
 * terminal scrolls only at start/end.
 */

#include "ulib.h"

struct wav_header {
    char riff[4];
    unsigned int file_size;
    char wave[4];
    char fmt[4];
    unsigned int fmt_size;
    unsigned short format;
    unsigned short channels;
    unsigned int sample_rate;
    unsigned int byte_rate;
    unsigned short block_align;
    unsigned short bits_per_sample;
};

static int find_data_chunk(int fd, unsigned int *data_size)
{
    char tag[4];
    unsigned int size;
    for (;;) {
        if (read(fd, tag, 4) != 4) return -1;
        if (read(fd, &size, 4) != 4) return -1;
        if (tag[0] == 'd' && tag[1] == 'a' && tag[2] == 't' && tag[3] == 'a') {
            *data_size = size;
            return 0;
        }
        lseek(fd, size, SEEK_CUR);
    }
}

#define OUT_RATE    44100
#define BUF_FRAMES  1024

/* ---- Player state shared between the two output paths ----------- */

static int          wav_fd;
static int          audio_fd;
static unsigned int data_start;          /* file offset of data block */
static unsigned int data_size;           /* total bytes in data block */
static unsigned int data_pos;            /* bytes consumed so far     */
static unsigned int byte_rate;
static int          paused;
static int          quit;

/* Resample state -- only used when in_rate != OUT_RATE. Has to be
 * resettable on seek so we don't carry stale fractional offsets
 * across the discontinuity. */
static unsigned int rs_step;
static unsigned int rs_frac;
static int          rs_in_valid;
static short        rs_inbuf[BUF_FRAMES * 2];

static void rs_reset(void)
{
    rs_frac     = 0;
    rs_in_valid = 0;
}

/* Format mm:ss into a 6-char buffer (NUL terminated). */
static void fmt_mmss(unsigned int sec, char *out)
{
    sprintf(out, "%d:%02d", sec / 60, sec % 60);
}

/* Repaint the status line in place -- only when something visible has
 * changed since the last call (either the elapsed second ticked over
 * or the paused state flipped). The output loop runs ~45 times per
 * second; without this guard the line was being redrawn every chunk
 * and the constant overwrite was visible as flicker on the terminal.
 * \r returns to column 0; trailing spaces wipe any leftover chars. */
static void status_line(unsigned int total_sec)
{
    static int last_elapsed = -1;
    static int last_paused  = -1;

    int elapsed = (int)(byte_rate ? data_pos / byte_rate : 0);
    if (elapsed == last_elapsed && paused == last_paused)
        return;
    last_elapsed = elapsed;
    last_paused  = paused;

    char el[16], to[16];
    fmt_mmss((unsigned int)elapsed, el);
    fmt_mmss(total_sec, to);
    printf("\r  %s / %s  [%s]   ", el, to, paused ? "paused " : "playing");
    /* ulib stdout is fully buffered (no '\n' flush), and our status
       line uses '\r' instead of '\n', so without this the next
       refresh -- and any user-visible "0:00" at start -- would sit in
       the buffer for up to STDIO_BUFSIZ bytes. */
    fflush(stdout);
}

/* Seek to byte offset within the data block, clipped to [0, data_size].
 * Always drains the audio ring so the user doesn't hear ~370 ms of
 * pre-seek samples bleed out before the new position kicks in. */
static void seek_to(unsigned int new_pos)
{
    if (new_pos > data_size) new_pos = data_size;
    /* Snap to a frame boundary so we don't desync L/R channels. */
    new_pos &= ~3u;
    data_pos = new_pos;
    lseek(wav_fd, (int)(data_start + new_pos), SEEK_SET);
    rs_reset();
    audioflush();
}

/* Drain any pending control keys. Called once per audio chunk. */
static void poll_keys(void)
{
    for (;;) {
        int c = term_getc_nb();
        if (c < 0) return;
        switch (c) {
        case ' ':
            paused = !paused;
            /* On entering pause, flush so the audio cuts off
               immediately instead of trailing the ring buffer. */
            if (paused)
                audioflush();
            break;
        case 'f': case 'F': {
            unsigned int delta = byte_rate * 10;
            unsigned int np = data_pos + delta;
            if (np > data_size) np = data_size;
            seek_to(np);
            break;
        }
        case 'b': case 'B': {
            unsigned int delta = byte_rate * 10;
            unsigned int np = data_pos > delta ? data_pos - delta : 0;
            seek_to(np);
            break;
        }
        case 'q': case 'Q':
        case 3:                  /* Ctrl-C */
            quit = 1;
            return;
        }
    }
}

/* ---- Output paths ----------------------------------------------- */
/*
 * Each "tick" consumes a small amount of input, writes the resulting
 * output buffer to /dev/audio, polls keys, and updates the status line.
 * The two paths look almost identical except for the resampling math.
 */

static void play_passthrough(unsigned int total_sec)
{
    char buf[BUF_FRAMES * 4];
    while (!quit && data_pos < data_size) {
        poll_keys();
        if (paused) {
            usleep(20000);
            status_line(total_sec);
            continue;
        }
        unsigned int want = sizeof(buf);
        unsigned int rem  = data_size - data_pos;
        if (want > rem) want = rem;
        int n = read(wav_fd, buf, (int)want);
        if (n <= 0) break;
        write(audio_fd, buf, n);
        data_pos += (unsigned int)n;
        status_line(total_sec);
    }
}

static void play_resample(int in_rate, unsigned int total_sec)
{
    short outbuf[BUF_FRAMES * 2];
    rs_step = ((unsigned int)in_rate << 16) / OUT_RATE;
    rs_reset();

    while (!quit && data_pos < data_size) {
        poll_keys();
        if (paused) {
            usleep(20000);
            status_line(total_sec);
            continue;
        }

        /* Slide consumed input frames to the front of the buffer. */
        int shift = (int)(rs_frac >> 16);
        if (shift > 0 && shift < rs_in_valid) {
            memmove(rs_inbuf, rs_inbuf + shift * 2,
                    (rs_in_valid - shift) * 4);
            rs_in_valid -= shift;
        } else if (shift >= rs_in_valid) {
            rs_in_valid = 0;
        }
        rs_frac &= 0xFFFF;

        /* Refill input from the WAV file. */
        if (rs_in_valid < BUF_FRAMES && data_pos < data_size) {
            unsigned int want = (BUF_FRAMES - rs_in_valid) * 4;
            unsigned int rem  = data_size - data_pos;
            if (want > rem) want = rem;
            int n = read(wav_fd, rs_inbuf + rs_in_valid * 2, (int)want);
            if (n <= 0) break;
            data_pos += (unsigned int)n;
            rs_in_valid += n / 4;
        }

        if (rs_in_valid == 0) break;

        /* Generate output: nearest input frame for each output step. */
        int out_count = 0;
        while (out_count < BUF_FRAMES) {
            int idx = (int)(rs_frac >> 16);
            if (idx >= rs_in_valid) break;
            outbuf[out_count * 2]     = rs_inbuf[idx * 2];
            outbuf[out_count * 2 + 1] = rs_inbuf[idx * 2 + 1];
            out_count++;
            rs_frac += rs_step;
        }

        if (out_count > 0)
            write(audio_fd, (char *)outbuf, out_count * 4);

        status_line(total_sec);
    }
}

static void on_sigint(int sig)
{
    (void)sig;
    quit = 1;
}

int main(int argc, char **argv)
{
    term_init();

    if (argc < 2) {
        printf("usage: play file.wav\n");
        exit(1);
    }

    wav_fd = open(argv[1], O_RDONLY);
    if (wav_fd < 0) {
        printf("play: cannot open %s\n", argv[1]);
        exit(1);
    }

    struct wav_header hdr;
    if (read(wav_fd, &hdr, sizeof(hdr)) != sizeof(hdr)) {
        printf("play: bad wav header\n");
        exit(1);
    }
    if (memcmp(hdr.riff, "RIFF", 4) != 0 || memcmp(hdr.wave, "WAVE", 4) != 0) {
        printf("play: not a WAV file\n");
        exit(1);
    }
    if (hdr.format != 1) {
        printf("play: not PCM format\n");
        exit(1);
    }
    if (hdr.bits_per_sample != 16 || hdr.channels != 2) {
        printf("play: need 16-bit stereo, got %d-bit %d-ch\n",
               hdr.bits_per_sample, hdr.channels);
        exit(1);
    }
    if (hdr.fmt_size > 16)
        lseek(wav_fd, hdr.fmt_size - 16, SEEK_CUR);
    if (find_data_chunk(wav_fd, &data_size) < 0) {
        printf("play: no data chunk found\n");
        exit(1);
    }

    /* Remember where the data block starts so seek_to() can compute
       absolute file offsets. find_data_chunk left the fd positioned
       at the first byte after the data tag+size header. */
    data_start = (unsigned int)lseek(wav_fd, 0, SEEK_CUR);
    byte_rate  = hdr.byte_rate;

    int in_rate = hdr.sample_rate;
    unsigned int total_sec = data_size / byte_rate;
    printf("play: %s -- %dHz 16-bit stereo, %d:%02d\n",
           argv[1], in_rate, total_sec / 60, total_sec % 60);
    printf("controls: space=pause  f=fwd 10s  b=back 10s  q=quit\n");

    audio_fd = open("/dev/audio", O_WRONLY);
    if (audio_fd < 0) {
        printf("play: cannot open /dev/audio\n");
        exit(1);
    }

    signal(SIGINT, on_sigint);

    if ((unsigned int)in_rate == OUT_RATE)
        play_passthrough(total_sec);
    else
        play_resample(in_rate, total_sec);

    /* Final status line + newline so the shell prompt lands cleanly. */
    status_line(total_sec);
    printf("\n");

    close(audio_fd);
    close(wav_fd);
    return 0;
}
