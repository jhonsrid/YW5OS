/*
 * beep.c - Play a tone through /dev/audio
 *
 * Usage: beep [freq] [duration_ms]
 *   freq        = frequency in Hz (default: 440)
 *   duration_ms = duration in milliseconds (default: 1000)
 *
 * Generates a square wave at the given frequency, 44.1kHz 16-bit stereo.
 */

#include "ulib.h"

#define SAMPLE_RATE 44100
#define CHANNELS    2
#define FRAME_SIZE  (CHANNELS * 2)  /* 4 bytes per stereo frame */
#define BUF_FRAMES  441             /* 10ms worth of frames */
#define BUF_SIZE    (BUF_FRAMES * FRAME_SIZE)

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

    int total_frames = (SAMPLE_RATE * duration_ms) / 1000;
    int half_period = SAMPLE_RATE / (2 * freq);
    if (half_period < 1) half_period = 1;

    short buf[BUF_FRAMES * CHANNELS];
    int sample_idx = 0;
    int frames_sent = 0;

    while (frames_sent < total_frames) {
        int chunk = total_frames - frames_sent;
        if (chunk > BUF_FRAMES) chunk = BUF_FRAMES;

        for (int i = 0; i < chunk; i++) {
            short val = ((sample_idx / half_period) & 1) ? 8000 : -8000;
            buf[i * CHANNELS]     = val;
            buf[i * CHANNELS + 1] = val;
            sample_idx++;
        }
        write(fd, (char *)buf, chunk * FRAME_SIZE);
        frames_sent += chunk;
    }

    close(fd);
    return 0;
}
