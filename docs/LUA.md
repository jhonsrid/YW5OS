# Lua

Lua 5.5.0 is available as `/bin/lua`. Scripts live under `/scripts/` on
the filesystem image; `require` will find them there in addition to the
usual `/lib/lua/5.5/` and current directory paths.

```bash
$ lua /scripts/helloworld.lua   # run a script
$ lua                           # REPL — Ctrl-C to exit
$ lua -e 'print(2^10)'          # one-liner
```

The interpreter is built from stock upstream Lua with a yw5os-specific
`luaconf.h`; sources are downloaded by the Makefile on first build and
cached under `tools/lua/lua-5.5.0/`.

---

## Core numeric types — **LUA_32BITS**

yw5os Lua is built with `LUA_32BITS` (plus `LUA_USE_C89`):

| Type           | Width  | Notes                                      |
|---             |---     |---                                         |
| `lua_Integer`  | 32-bit | C `int`                                    |
| `lua_Number`   | 32-bit | C `float` — **single precision** only      |

Consequences:

- Integers overflow at ±2³¹. `math.maxinteger` is `2147483647`. Large
  64-bit-looking math (`2^40` etc.) gets evaluated in float and loses
  precision.
- `lua_Number` carries ~7 decimal digits. Numeric literals like
  `0.123456789` truncate to ~7 significant digits.
- `string.format("%g", 1/3)` prints `0.33333334` (single-precision).
- Hex float literals (`0x1.8p3`) and `%a` / `%A` format specifiers are
  **not supported** (C89 restriction). Decimal literals with `e` /
  `E` exponents work.
- `string.pack` / `string.unpack` format codes for 64-bit floats
  (`"d"`) still work but lose precision via the 32-bit pipeline —
  they will not round-trip a native `double`.

All `lua_Number` arithmetic on the 486 goes through the yw5os
soft-float runtime (no FPU). Float operations are **~100× slower than
integer operations**. For inner loops, prefer integers and bitshifts:
`(x << 8)` for fixed-point, `x // y` for integer division, `x & 0xFF`
for wrap, etc.

---

## Standard-library coverage

Auto-opened modules (both `require`-able and exposed as globals):

| Module    | Status             | Notes                                        |
|---        |---                 |---                                           |
| `string`  | **complete**       | Including `string.pack` / `unpack` / `format`|
| `table`   | **complete**       |                                              |
| `math`    | single-precision   | See approximations table below               |
| `io`      | mostly             | No `io.popen` (no `system()` on yw5os)       |
| `os`      | subset             | `os.execute` returns -1, `os.tmpname` is nil |
| `coroutine` | **complete**     |                                              |
| `utf8`    | **complete**       |                                              |
| `debug`   | **complete**       | Interferes with pcall-based Ctrl-C handling  |
| `package` | **stubbed**        | `loadlib` / C `require` are inert            |

### `math` approximations

The libm shipped with `_lua` is a compact Taylor/Newton implementation,
not IEEE-754-correct. Accuracy is enough for demos, games, and
everyday scripting; not suitable for scientific work.

| Function          | Accuracy                                  |
|---                |---                                        |
| `floor`, `ceil`, `abs`, `fmod`, `modf` | exact (bit-manipulation) |
| `sqrt`            | 6 Newton iterations, ~1 ulp               |
| `exp`, `log`      | Taylor series, few-ulps error              |
| `pow`             | `exp(y*log(x))`                            |
| `sin`, `cos`, `tan` | 5-term Taylor after range reduction      |
| `asin`, `acos`    | via `atan2`                                |
| `atan`, `atan2`   | alternating series, slower near \|x\|≈1   |

`math.huge`, `math.pi`, `math.maxinteger`, `math.mininteger` are
correct values. `math.random` / `math.randomseed` use Lua's built-in
xoshiro256** and don't touch the FPU — fast.

### `os` caveats

- `os.execute(cmd)` — always returns `-1, "exit", -1`. yw5os has no
  in-process shell helper.
- `os.tmpname`, `os.tmpfile` — return `nil` / error.
- `os.remove(path)` — works (delegates to `unlink`).
- `os.rename` — works.
- `os.getenv` / no `setenv` from Lua (Lua 5.5 doesn't expose setenv).
- `os.time`, `os.clock` — work. `os.clock()` granularity is 10 ms
  (one kernel tick), so fine timing needs `for i=1,N do ... end` and
  dividing the measured elapsed time by `N`.
- `os.date` — works. `strftime` is stubbed, so custom format strings
  return empty; `os.date()` with no args returns a platform-specific
  default.

### `io` caveats

- `io.open` / `io.read` / `io.write` / `io.lines` — all fine.
- `io.popen` — not supported (returns error).
- Binary mode and text mode are the same; no `\r\n` translation.

### `package` / `require`

The package library opens but **`package.loadlib` is a no-op** — yw5os
has no dynamic linker. C modules cannot be loaded at runtime. All
native extensions must be compiled into `_lua` itself
(see `tools/lua/hw/yw5os_hw.c`).

`LUA_PATH` defaults to:

```
/lib/lua/5.5/?.lua;/lib/lua/5.5/?/init.lua;\
/scripts/?.lua;/scripts/?/init.lua;\
./?.lua;./?/init.lua
```

`LUA_CPATH` defaults to `./?.so` but is unused.

---

## The `yw5os` module

Auto-opened as a global. Three submodules:

```lua
yw5os.vga      -- Mode 13h framebuffer + drawing
yw5os.opl3     -- FM synthesizer
yw5os.audio    -- SB16 digital PCM
```

Full API summary (signatures use Lua docstring notation):

### `yw5os.vga`

```lua
vga.open()                            -- enter Mode 13h, returns screen handle
vga.surface(w, h)                     -- allocate a w×h RAM surface
vga.rgb332(r, g, b)                   -- pack 0..255 RGB → palette index
vga.pacer(fps)                        -- frame-rate pacer object
```

Surface methods (both screen and RAM surfaces):

```lua
s:width()  /  s:height()
s:fill(colour)
s:pixel(x, y, c)  /  s:get(x, y)
s:hline(x, y, w, c)  /  s:vline(x, y, h, c)
s:rect(x, y, w, h, c)
s:rect_outline(x, y, w, h, thick, c)
s:line(x0, y0, x1, y1, c)
s:circle(cx, cy, r, c, fill)          -- fill = truthy for solid
s:blit(src, dx, dy)                   -- whole-surface blit
s:blit(src, sx, sy, w, h, dx, dy)     -- sub-rect blit
s:blit_masked(src, sx, sy, w, h, dx, dy, key)
s:text(x, y, string, fg, bg)          -- 8x8 ASCII font; bg=-1 transparent
```

Screen-only:

```lua
screen:present(src_surface)           -- full vsync + LFB blit
screen:present(src_surface, x, y, w, h)  -- dirty-rect blit
screen:vsync()                        -- wait for next vretrace
```

Pacer:

```lua
p:wait()                              -- sleep until next frame edge
```

### `yw5os.opl3`

```lua
opl3.reg(reg, val)                    -- raw 9-bit register write
opl3.keyon(ch, fnum, block)
opl3.keyoff(ch)
opl3.note(ch, midi_note)              -- 0..127, MIDI → fnum/block internally
opl3.voice{
    ch   = n,                         -- 0..8 (bank 0)
    op   = {mod_op, car_op},
    mult = {mod_mult, car_mult},      -- 0..15
    tl   = {mod_tl, car_tl},          -- 0..63, 0 = loudest
    ar_dr= {mod_ar_dr, car_ar_dr},    -- 0xAD byte
    sl_rr= {mod_sl_rr, car_sl_rr},    -- 0xSR byte
    fbcnt= byte,                      -- feedback+connection+pan
    vib  = {mod_vib, car_vib},        -- booleans
}
```

The kernel silences all OPL3 voices on process exit — long-release pad
voices will not hang when the script quits.

### `yw5os.audio`

```lua
audio.open()                          -- returns AudioDev (/dev/audio)
audio.flush()                         -- drop everything in the ring
audio.tone{freq, ms, vol, shape}      -- shape = "sine" | "square" | "saw"
audio.noise{ms, vol}
audio.silence(ms)
audio.wav_load(path)                  -- load WAV file → SampleBuf
audio.concat{a, b, c, ...}
audio.mix{a, b, c, ...}

dev:write(samplebuf)                  -- blocks until ring has space
dev:close()

samplebuf:frames()  /  samplebuf:ms()
```

Samples are always 16-bit signed LE stereo at 44.1 kHz.

**Warning**: `dev:write` can block **indefinitely** if QEMU exposes
SB16 DSP ports but has no host audio sink wired — the DMA interrupt
never fires, the kernel ring-buffer fills, the write sleeps on it
forever. Run with either a working audio sink (`-audiodev coreaudio,…`
/ `-audiodev pa,…`) or no `-device sb16` at all (the write then
returns -1 immediately because `sb_present == 0`). The `make run`
target in the top-level Makefile wires both correctly.

---

## Performance notes

The 486 without FPU and with single-threaded Lua is a specific
envelope. Rough guidance for a 66 MHz 486DX2 (real hardware):

| Operation                                   | Cost             |
|---                                          |---               |
| Integer `+`, `-`, `&`, `|`, `<<`, `>>`     | ~fast           |
| Float `+`, `*`, `/` (soft-float)            | ~50-300 ops/ms  |
| `s:pixel(x, y, c)` (one Surface method)     | ~1-3 µs          |
| `s:fill(c)` (320×200 memset)                | ~1 ms            |
| `s:blit(w=320, h=200)` (RAM→RAM)            | ~1-2 ms          |
| `screen:present(back)` (full 64 KB, MMIO)   | ~20-30 ms        |
| `screen:present(back, x, y, w, h)` (rect)   | proportional     |
| `opl3.reg(r, v)` (one port write)           | ~5 µs            |
| `opl3.note(ch, midi)` (three ports)         | ~15 µs           |
| `dev:write(samplebuf)` (ring has space)     | ~memcpy time     |

Rules of thumb for script-land:

1. **Never iterate pixels from Lua.** A pure-Lua loop writing pixels
   at `dst:pixel()` speed tops out at ~5 fps for a 65×65 sphere (we
   measured ~72× slower than the equivalent C primitive). Put
   per-pixel work behind a Surface primitive or compile a dedicated
   C op into `_lua`.
2. **Draw to a RAM back buffer, present once per frame.** Direct LFB
   writes trap per-byte into QEMU's emulated VGA path and flicker
   visibly — the whole point of `screen:present()` is a single atomic
   vsync + MMIO blit.
3. **Present dirty rects when you can.** A full-screen present is
   MMIO-bound at 20-30 ms; a small rect is proportional.
4. **Integers for hot math.** Mixing floats in an inner loop pays
   the soft-float tax every iteration. Fixed-point (e.g. Q8:`x << 8`)
   is a classic alternative and runs at integer speed.
5. **Precompute.** LUTs built once at startup beat per-frame
   recomputation even when the math isn't hot.

---

## Binary / memory footprint

- `_lua` binary: ~242 KB (Lua VM + core libs + soft-float +
  `yw5os.*` module + 8×8 font).
- Lua runtime base memory after `luaL_openlibs`: ~200 KB heap. Enough
  for realistic scripts, but a 486 machine with 2-4 MB of RAM will
  notice if you allocate millions of table entries.
- Scripts: `/scripts/` is read-only at runtime; edit the source files
  on the host, rerun `make` to refresh the disk/floppy images.

Lua ships on `disk.img` always; on `floppy.img` it fits alongside the
standard tools thanks to the relaxed FS_LBA layout (see
`docs/COMMANDS.md` for floppy-fs budget details).

---

## Signal & Ctrl-C handling

Lua installs its own SIGINT handler (`laction`) during each script
call. The handler raises an `"interrupted!"` Lua error on the next VM
step, which unwinds through `pcall` and terminates the script cleanly.

Side-effects of this:

- Long C primitives **cannot be interrupted** mid-call: a
  `dev:write(big_samplebuf)` that's sleeping on the audio ring will
  only abort once it returns to the Lua VM.
- The kernel backstop (`opl3_silence` on process exit) still fires
  even if Lua never gets the chance, so nothing audible lingers.
- `fbmap`'s ownership is released by the kernel's `proc_release_fb`
  on exit — graphics mode always returns to text mode cleanly.

---

## Examples on disk

- `/scripts/helloworld.lua` — smoke test (`print`, `string.format`,
  `_VERSION`).
- `/scripts/demo.lua` — showcase: starfield + 6-voice OPL3 pad with
  8-chord progression + software amplitude envelope.

---

## See also

- `docs/LIBC.md` — the C libc behind Lua's stdio shims.
- `docs/GRAPHICS.md` — kernel-level framebuffer details.
- `docs/SOUND.md` — SB16 / OPL3 driver architecture.
- Source: `tools/lua/hw/yw5os_hw.c` (native module),
  `tools/lua/libm/` (soft-float + libm shims),
  `tools/lua/patches/luaconf.h` (build config).
