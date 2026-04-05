/*
 * beep.c - Play a tone through /dev/audio
 *
 * Usage: beep [freq] [duration_ms]
 *   freq        = frequency in Hz (default: 440)
 *   duration_ms = duration in milliseconds (default: 1000)
 *
 * Generates a square wave at the given frequency, 48kHz 16-bit stereo.
 */

#include "ulib.h"

/* Audio format: 48kHz, 16-bit stereo (matches USB audio device) */
#define SAMPLE_RATE 48000
#define CHANNELS    2
#define PKT_SAMPLES 48    /* samples per 1ms USB packet */
#define PKT_SIZE    (PKT_SAMPLES * CHANNELS * 2)  /* 192 bytes */

int main(int argc, char **argv)
{
    int freq = 440;
    int duration_ms = 1000;

    if (argc > 1) freq = atoi(argv[1]);
    if (argc > 2) duration_ms = atoi(argv[2]);
    if (freq <= 0) freq = 440;
    if (duration_ms <= 0) duration_ms = 1000;

    int fd = open("/dev/audio", O_WRONLY);
    if (fd < 0) {
        printf("beep: cannot open /dev/audio\n");
        exit(1);
    }

    printf("beep: %d Hz for %d ms\n", freq, duration_ms);

    /* Total packets to send */
    int total_pkts = (duration_ms * SAMPLE_RATE) / (PKT_SAMPLES * 1000);
    int half_period = SAMPLE_RATE / (2 * freq);
    if (half_period < 1) half_period = 1;

    short buf[PKT_SAMPLES * CHANNELS];
    int sample_idx = 0;

    for (int p = 0; p < total_pkts; p++) {
        for (int i = 0; i < PKT_SAMPLES; i++) {
            /* Square wave: alternate between +amplitude and -amplitude */
            short val = ((sample_idx / half_period) & 1) ? 8000 : -8000;
            buf[i * CHANNELS]     = val;  /* left */
            buf[i * CHANNELS + 1] = val;  /* right */
            sample_idx++;
        }
        write(fd, (char *)buf, PKT_SIZE);
    }

    close(fd);
    return 0;
}
