# Framebuffer Graphics

The kernel sits in VGA text mode 3 (80x25 colour text at `0xB8000`) by default. User programs that want pixel graphics call `fbmap()` to switch the card to Mode 13h (320x200x8, linear at `0xA0000`) and get the framebuffer mapped into their address space:

```bash
$ gfxtest    # Color bars, rects, circles, lines -- static test pattern
$ bounce     # Spinning antialiased red/white checkerboard ball
```

The 256-colour palette is set up at `fbmap` time as a 3-3-2 RGB cube (3 bits R, 3 bits G, 2 bits B), so user code can pack a colour with `((r & 0xE0) | ((g & 0xE0) >> 3) | ((b & 0xC0) >> 6))` and write it directly to the framebuffer. `fbinfo()` returns resolution, pitch, and size.

For tear-free animation, `fbpresent(src, x, y, w, h)` is an atomic syscall that waits for the next CRTC vretrace edge and blits a dirty rectangle from a user back-buffer to the LFB with interrupts off, so the timer can't preempt it mid-blit. See `user/bounce.c` for an example using a 60 fps frame pacer + dirty bbox.

`fbmap` is single-owner -- the first process to call it owns the card; `proc_release_fb` drops it back to text mode 3 on exit so the kernel console reappears. Mode 13h has only 64 KiB of VRAM (chain-4 linear), so there's no hardware page flipping; the back-buffer + dirty-rect present model substitutes for it.
