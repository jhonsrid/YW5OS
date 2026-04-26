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

## Core numeric types

yw5os requires a 486DX or above (x87 FPU always present). Lua's number
types are:

| Type           | Width  | Notes                                                |
|---             |---     |---                                                   |
| `lua_Integer`  | 32-bit | C `int`. `math.maxinteger = 2147483647`.             |
| `lua_Number`   | 64-bit | C `double`, IEEE-754. Native 80387 hardware.         |

Consequences:

- Integer overflow still bites at ±2³¹: `2^40` is fine (evaluated as a
  double), but a constructor like `1 << 32` yields 0. Use double
  literals (`1e15`, `2^40`) when you need range past 2³¹.
- Numeric literals carry full `double` precision (~15-17 decimal
  digits). `0.123456789` round-trips exactly; `string.format("%g", 1/3)`
  prints `0.33333333333333`.
- Hex float literals (`0x1.8p3`) and `%a` / `%A` format specifiers
  **are supported** (handled by yw5os's Lua-side formatter; ulib's
  generic snprintf still doesn't do floats, only Lua's path does).
- `string.pack` / `string.unpack` format codes for `"d"` (64-bit
  double) round-trip exactly. `"f"` (single) is converted via the
  387's natural float store and is bit-exact for representable values.

All `lua_Number` arithmetic runs on the 80387: `fadd`, `fmul`,
`fdiv`, `fsqrt`, `fsin`, `fcos`, `fpatan`, `fyl2x`, `f2xm1`/`fscale`
are emitted directly. Performance went from "~50-300 float ops/ms via
soft-float" before to **~5,000-10,000 float ops/ms** on a 486DX2/66
(estimate; real-hardware benchmarks pending). Integer ops are still
faster — VM dispatch dominates either way — but the soft-float tax
that made fixed-point a hard requirement is gone. Mix floats freely
in hot code where it's clearer.

The kernel context-switches the FPU eagerly (`fnsave`/`frstor` in
`sched()`), so processes can use floats without interfering. See
`kernel/proc.c::sched()` and `kernel/proc.c::scheduler()`.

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

### `math` accuracy

Functions are thin wrappers over single 80387 instructions; accuracy
is whatever the FPU delivers (typically ~1 ulp for normal numbers,
worse for sin/cos with large arguments).

| Function          | Implementation                                  |
|---                |---                                              |
| `abs`             | `fabs`                                          |
| `sqrt`            | `fsqrt`                                         |
| `floor`, `ceil`   | `frndint` with rounding-mode override           |
| `fmod`            | `fprem` loop                                    |
| `modf`            | `trunc` + subtract                              |
| `sin`, `cos`      | `fsin` / `fcos` (accurate for \|x\| < ~2³²)     |
| `tan`             | `fptan`                                         |
| `atan`, `atan2`   | `fpatan`                                        |
| `asin`, `acos`    | derived from `atan2`                            |
| `exp`             | `fldl2e` + `f2xm1` + `fscale`                   |
| `log`, `log10`, `log2` | `fyl2x` with the appropriate constant      |
| `pow`             | `fyl2x` + `f2xm1` + `fscale`                    |

The 387's `fsin`/`fcos` lose accuracy for very large arguments (above
~2³²) because the internal range reduction uses a finite π. Real glibc
does explicit reduction; we don't, on the assumption that scripts
don't push past that range. If you're feeding huge values into
trigonometry, range-reduce in Lua first.

`math.huge`, `math.pi`, `math.maxinteger`, `math.mininteger` are
correct values. `math.random` / `math.randomseed` use Lua's built-in
xoshiro256** and don't touch the FPU — they were already fast.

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

| Operation                                   | Cost                |
|---                                          |---                  |
| Integer `+`, `-`, `&`, `\|`, `<<`, `>>`     | ~fast               |
| Float `+`, `*`, `/` (native 80387)          | ~5,000-10,000 ops/ms|
| `s:pixel(x, y, c)` (one Surface method)     | ~1-3 µs             |
| `s:fill(c)` (320×200 memset)                | ~1 ms               |
| `s:blit(w=320, h=200)` (RAM→RAM)            | ~1-2 ms             |
| `screen:present(back)` (full 64 KB, MMIO)   | ~20-30 ms           |
| `screen:present(back, x, y, w, h)` (rect)   | proportional        |
| `opl3.reg(r, v)` (one port write)           | ~5 µs               |
| `opl3.note(ch, midi)` (three ports)         | ~15 µs              |
| `dev:write(samplebuf)` (ring has space)     | ~memcpy time        |

Rules of thumb for script-land:

1. **Never iterate pixels from Lua.** Even with native FPU, a pure-Lua
   loop writing pixels via `dst:pixel()` is dominated by VM dispatch
   overhead, not arithmetic. Put per-pixel work behind a Surface
   primitive or compile a dedicated C op into `_lua`.
2. **Draw to a RAM back buffer, present once per frame.** Direct LFB
   writes trap per-byte into QEMU's emulated VGA path and flicker
   visibly — the whole point of `screen:present()` is a single atomic
   vsync + MMIO blit.
3. **Present dirty rects when you can.** A full-screen present is
   MMIO-bound at 20-30 ms; a small rect is proportional.
4. **Floats are no longer the enemy** (they were under the old
   soft-float build). Use them when they're clearer. The cost is now
   in VM dispatch rather than the arithmetic itself.
5. **Precompute.** LUTs built once at startup still beat per-frame
   recomputation when the inner loop is otherwise tight.

---

## Binary / memory footprint

- `_lua` binary: ~238 KB (Lua VM + core libs + libm via 387 inline asm
  + 64-bit-int division helpers + `yw5os.*` module + 8×8 font).
- Lua runtime base memory after `luaL_openlibs`: ~200 KB heap. Enough
  for realistic scripts, but a 486 machine with 2-4 MB of RAM will
  notice if you allocate millions of table entries.
- Scripts: `/scripts/` is writable at runtime, but edits there don't
  survive a rebuild — edit the source files on the host and rerun
  `make` to refresh the disk/floppy images.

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
  `tools/lua/libm/libm.c` (387 inline-asm libm),
  `tools/lua/libm/lua_syshims.c` (Lua-side `snprintf` / `strtod`),
  `tools/lua/libm/int64div.c` (compiler-rt int helpers),
  `tools/lua/patches/luaconf.h` (build config).
