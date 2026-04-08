/*
 * play.c - Simple WAV file player
 *
 * Usage: play file.wav
 *
 * Reads a 16-bit stereo PCM WAV file and writes samples to /dev/audio.
 * /dev/audio runs at 44.1kHz (the SB16's native rate). For files at
 * other rates, performs nearest-neighbor resampling (just index math,
 * no multiplies per sample).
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

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: play file.wav\n");
        exit(1);
    }

    int wav = open(argv[1], O_RDONLY);
    if (wav < 0) {
        printf("play: cannot open %s\n", argv[1]);
        exit(1);
    }

    struct wav_header hdr;
    if (read(wav, &hdr, sizeof(hdr)) != sizeof(hdr)) {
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
        lseek(wav, hdr.fmt_size - 16, SEEK_CUR);

    unsigned int data_size;
    if (find_data_chunk(wav, &data_size) < 0) {
        printf("play: no data chunk found\n");
        exit(1);
    }

    int in_rate = hdr.sample_rate;
    int duration = data_size / hdr.byte_rate;
    printf("play: %s — %dHz 16-bit stereo, %d:%02d\n",
           argv[1], in_rate, duration / 60, duration % 60);

    int audio = open("/dev/audio", O_WRONLY);
    if (audio < 0) {
        printf("play: cannot open /dev/audio\n");
        exit(1);
    }

    if ((unsigned int)in_rate == OUT_RATE) {
        /* Native 44.1kHz — straight passthrough */
        char buf[BUF_FRAMES * 4];
        unsigned int remaining = data_size;
        while (remaining > 0) {
            int chunk = sizeof(buf);
            if ((unsigned int)chunk > remaining) chunk = remaining;
            int n = read(wav, buf, chunk);
            if (n <= 0) break;
            write(audio, buf, n);
            remaining -= n;
        }
    } else {
        /*
         * Nearest-neighbor resample from in_rate to 44.1kHz.
         * Uses 16.16 fixed-point stepping — just index math, no multiplies
         * per sample (the multiply is once per buffer to compute the step).
         */
        short inbuf[BUF_FRAMES * 2];
        short outbuf[BUF_FRAMES * 2];
        unsigned int step = ((unsigned int)in_rate << 16) / OUT_RATE;
        unsigned int frac = 0;
        unsigned int remaining = data_size;
        int in_valid = 0;

        for (;;) {
            /* Refill input buffer */
            int shift = (int)(frac >> 16);
            if (shift > 0 && shift < in_valid) {
                memmove(inbuf, inbuf + shift * 2, (in_valid - shift) * 4);
                in_valid -= shift;
            } else if (shift >= in_valid) {
                in_valid = 0;
            }
            frac &= 0xFFFF;

            if (in_valid < BUF_FRAMES && remaining > 0) {
                int want = (BUF_FRAMES - in_valid) * 4;
                if ((unsigned int)want > remaining) want = remaining;
                int n = read(wav, inbuf + in_valid * 2, want);
                if (n <= 0) break;
                remaining -= n;
                in_valid += n / 4;
            }

            if (in_valid == 0) break;

            /* Generate output: pick nearest input sample */
            int out_count = 0;
            while (out_count < BUF_FRAMES) {
                int idx = (int)(frac >> 16);
                if (idx >= in_valid) break;
                outbuf[out_count * 2]     = inbuf[idx * 2];
                outbuf[out_count * 2 + 1] = inbuf[idx * 2 + 1];
                out_count++;
                frac += step;
            }

            if (out_count > 0)
                write(audio, (char *)outbuf, out_count * 4);

            if ((int)(frac >> 16) >= in_valid && remaining == 0)
                break;
        }
    }

    close(audio);
    close(wav);
    return 0;
}
