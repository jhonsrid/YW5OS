# Sound

Audio output is provided via a Sound Blaster 16 ISA driver. The driver streams 44.1 kHz, 16-bit signed stereo PCM from `/dev/audio` to the host speaker via 16-bit ISA DMA channel 5 with auto-init double buffering.

```bash
$ beep              # 440 Hz tone for 1 second
$ beep 880 500      # 880 Hz for 500ms
$ play /media/test.wav  # Play a WAV file
```

Programs write raw PCM samples (44.1 kHz, 16-bit signed LE, stereo) to `/dev/audio`:

```c
int fd = open("/dev/audio", O_WRONLY);
short samples[88];  /* 44 stereo frames ≈ 1ms of audio */
/* fill samples... */
write(fd, samples, sizeof(samples));
close(fd);
```

The kernel driver feeds an 8 KiB DMA double-buffer from a 64 KiB ring buffer; the SB16 raises IRQ5 at each half-buffer boundary and the handler refills the just-played half. See `user/beep.c` for tone generation and `user/play.c` for WAV file playback.

OPL2/OPL3 is also supported via normal ports.
