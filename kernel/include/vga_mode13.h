#pragma once

/*
 * vga_mode13.h - VGA Mode 13h (320x200, 256 colours, linear).
 *
 * The classic DOS-era 256-colour graphics mode. Unlike Mode X,
 * Mode 13h uses chain-4 addressing: the four VGA planes are
 * automatically interleaved so consecutive byte addresses map to
 * consecutive pixels. From the CPU's point of view it's a flat
 * 64,000-byte (320x200) framebuffer at physical 0xA0000:
 *
 *      pixel (x, y) = byte at offset y * 320 + x
 *
 * No Map Mask juggling, no plane switching -- `fb[y*320+x] = c;`
 * just works. memset() / memcpy() also Just Work for solid fills
 * and back-buffer flushes.
 *
 * Trade-off vs Mode X: Mode 13h fits exactly one screen in the
 * 64 KiB CPU window, so there's no second buffer in VRAM that we
 * could swap to via the CRTC start-address registers -- i.e. no
 * hardware page flipping. User code that wants double buffering
 * allocates its own back buffer in regular RAM and memcpys it to
 * the LFB on each frame (optionally vsync-locked via fbvsync).
 *
 * The kernel itself never enters Mode 13h -- the kernel console
 * stays in BIOS text mode 3 throughout. Graphics applications go
 * through the fbmap/fbinfo/fbflip/fbvsync syscalls, which call
 * vga_enter_mode13() and friends. On process exit the kernel
 * calls vga_exit_mode13_to_text3() to restore the card so the
 * text console becomes visible again.
 */

#include "types.h"

#define VGA_MODE13_WIDTH    320
#define VGA_MODE13_HEIGHT   200
#define VGA_MODE13_PITCH    320          /* one byte per pixel       */
#define VGA_MODE13_BYTES    (VGA_MODE13_WIDTH * VGA_MODE13_HEIGHT)

#define VGA_MEMORY_PHYS     0xA0000u
#define VGA_MEMORY_SIZE     0x10000u     /* 64 KiB CPU window         */

/* Switch from BIOS text mode 3 into Mode 13h. Programs the
 * Sequencer / CRTC / Graphics Controller / Attribute Controller
 * register sets that the BIOS would write for int 10h AX=0x13.
 * The DAC is left untouched here -- call vga_palette_setup_332()
 * separately if you want a known palette. After this returns the
 * card is scanning out 320x200 from VRAM offset 0; the CPU window
 * at 0xA0000 is live and ready for direct byte writes. */
void vga_enter_mode13(void);

/* Restore the card to BIOS text mode 3 (80x25, character buffer
 * at 0xB8000) by replaying the snapshot taken at boot. The kernel
 * text console becomes visible again. */
void vga_exit_mode13_to_text3(void);

/* Program the VGA DAC with a 256-entry 3-3-2 palette so that an
 * 8-bit pixel value Rrrgggbb maps directly to the matching RGB
 * colour. */
void vga_palette_setup_332(void);

/* Upload a 256-entry RGB palette to the DAC. `rgb` points to 768
 * bytes (R0,G0,B0,R1,G1,B1,...,R255,G255,B255) where each channel
 * is 0..255 (8-bit). The DAC takes 6-bit values, so we shift down. */
void vga_palette_load_rgb(const uint8 *rgb);

/* Snapshot the BIOS-initialised VGA register state and the
 * plane-2 font at boot, while the card is still in text mode 3.
 * vga_exit_mode13_to_text3 uses this snapshot to restore the card
 * cleanly without needing hand-coded text-mode register values. */
void vga_save_text_state(void);
