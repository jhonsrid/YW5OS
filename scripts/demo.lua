-- demo.lua — graphics + ambient sound showcase for the yw5os Lua module.
--
--   Starfield          perspective-projected stars, fixed-point math
--   OPL3 pad           8-chord progression on 6 FM voices:
--                          ch 0..2   warm pad  (chord triad, slow attack)
--                          ch 3      deep bass (chord root 2 octaves down)
--                          ch 4      bell arp  (cycles through the chord)
--                          ch 5      air pad   (root+octave, heavy vibrato)
--   HUD                title, chord label, frame counter
--
-- All tight loops are behind Surface primitives; Lua just orchestrates.
-- Press Ctrl-C to quit.

local vga, opl3 = yw5os.vga, yw5os.opl3
local W, H = 320, 200
local CX, CY = W // 2, H // 2

local screen = vga.open()
local back   = vga.surface(W, H)
local pacer  = vga.pacer(30)

-- ---- OPL3 voice bank --------------------------------------------

-- Warm pad (channels 0, 1, 2) — slow attack, sustained level, long
-- release so held chord notes swell rather than stab.
for ch = 0, 2 do
    opl3.voice{
        ch    = ch,
        op    = {ch, ch + 3},
        mult  = {1, 1},
        tl    = {0x18, 0x08},
        ar_dr = {0x80, 0x60},
        sl_rr = {0x55, 0x33},
        fbcnt = 0x36,
        vib   = {true, true},
    }
end

-- Deep bass (channel 3, ops 6/9) — low mult, moderate attack, quiet
-- modulator; produces a pillowy sub-bass.
opl3.voice{
    ch    = 3,
    op    = {6, 9},
    mult  = {1, 1},
    tl    = {0x12, 0x04},
    ar_dr = {0x70, 0x50},
    sl_rr = {0x44, 0x33},
    fbcnt = 0x3E,
    vib   = {false, false},
}

-- Bell / arp (channel 4, ops 7/10) — fast attack, long sustain, medium
-- release. High mult on carrier gives a bright, bell-like partial.
opl3.voice{
    ch    = 4,
    op    = {7, 10},
    mult  = {1, 4},
    tl    = {0x22, 0x08},
    ar_dr = {0xF0, 0x80},
    sl_rr = {0x33, 0x55},
    fbcnt = 0x34,
    vib   = {false, false},
}

-- Air pad (channel 5, ops 8/11) — very slow attack with strong vibrato
-- on both operators; sits high above the main pad as a shimmery halo.
opl3.voice{
    ch    = 5,
    op    = {8, 11},
    mult  = {2, 3},
    tl    = {0x28, 0x14},
    ar_dr = {0x40, 0x40},
    sl_rr = {0x44, 0x22},
    fbcnt = 0x34,
    vib   = {true, true},
}

-- 8-chord progression with extended colour tones (7ths, 9ths). pad is
-- three held notes; bass is root two octaves down; arp is a 4-note
-- cycle sampled over the bar. All values are MIDI note numbers.
local chords = {
    { name = "Am",    pad = {57, 60, 64}, bass = 45, arp = {69, 72, 76, 72} },
    { name = "Em7",   pad = {52, 55, 59}, bass = 40, arp = {64, 67, 71, 67} },
    { name = "Fmaj7", pad = {53, 57, 60}, bass = 41, arp = {65, 69, 72, 76} },
    { name = "Cmaj9", pad = {55, 59, 62}, bass = 36, arp = {64, 67, 71, 72} },
    { name = "Dm7",   pad = {53, 57, 60}, bass = 38, arp = {65, 69, 72, 69} },
    { name = "G",     pad = {55, 59, 62}, bass = 43, arp = {67, 71, 74, 71} },
    { name = "Am7",   pad = {57, 60, 64}, bass = 45, arp = {67, 72, 76, 72} },
    { name = "Gsus4", pad = {55, 60, 62}, bass = 43, arp = {65, 67, 72, 67} },
}

-- ---- Timing & amplitude envelope --------------------------------

local FRAMES_PER_CHORD = 90      -- 3 s at 30 fps — ambient tempo
local FRAMES_PER_ARP   = 15      -- one bell hit every 0.5 s
local ENV_ATTACK       = 20      -- ~0.67 s swell-in
local ENV_RELEASE      = 20      -- ~0.67 s fade-out
local ENV_TL_MIN       = 0x00    -- 0 dB cut (loudest)
local ENV_TL_MAX       = 0x28    -- ~30 dB cut (practically silent)

-- Pre-compute the per-frame TL curve once. Indexed 0..FRAMES_PER_CHORD-1,
-- returns an OPL3 Total-Level attenuation: higher = quieter.
--
--   0 ─┐             ┌─ 0   (full volume)
--      │\           /│
--      │ \  hold   / │
--      │  \_______/  │
--  MAX ┴             ┴─ MAX (silent)
--      0    ...    89
local env_tl = {}
for f = 0, FRAMES_PER_CHORD - 1 do
    local tl
    if f < ENV_ATTACK then
        tl = ENV_TL_MAX - (f * ENV_TL_MAX) // ENV_ATTACK
    elseif f >= FRAMES_PER_CHORD - ENV_RELEASE then
        local r = f - (FRAMES_PER_CHORD - ENV_RELEASE)
        tl = (r * ENV_TL_MAX) // ENV_RELEASE
    else
        tl = ENV_TL_MIN
    end
    env_tl[f] = tl
end

-- OPL3 carrier-op TL registers for each enveloped channel. Channel 4
-- (bell) is skipped — its pluck is already short, TL modulation would
-- swallow the attack. Reg layout: 0x40 + op.
local ENV_TL_REGS = {
    0x40 + 3,    -- ch 0 pad  carrier
    0x40 + 4,    -- ch 1 pad  carrier
    0x40 + 5,    -- ch 2 pad  carrier
    0x40 + 9,    -- ch 3 bass carrier
    0x40 + 11,   -- ch 5 air  carrier
}

-- ---- Colours ----------------------------------------------------

local GRID_COL  = vga.rgb332(0,   32,  96)   -- dark blue, survives 3-3-2
local CHORD_COL = vga.rgb332(255, 192, 64)
local TITLE_COL = vga.rgb332(128, 200, 255)
local DIM_COL   = vga.rgb332(96,  96,  96)
local BLACK     = 0x00

-- Star brightness ramp (closest → farthest).
local star_pal = {
    vga.rgb332(255, 255, 255),
    vga.rgb332(220, 220, 220),
    vga.rgb332(170, 170, 170),
    vga.rgb332(110, 110, 110),
}

-- ---- Stars ------------------------------------------------------

math.randomseed(7)
local NSTARS = 120
local SPEED  = 10
local SXY    = 400
local ZMAX   = 500

local sx, sy, sz = {}, {}, {}
for i = 1, NSTARS do
    sx[i] = math.random(-SXY, SXY)
    sy[i] = math.random(-SXY, SXY)
    sz[i] = math.random(80, ZMAX)
end

-- ---- Main loop --------------------------------------------------

local frame     = 0
local chord_idx = 0
local arp_step  = 0

while true do
    frame = frame + 1
    local fic = (frame - 1) % FRAMES_PER_CHORD   -- frame-in-chord: 0..89

    -- Chord change: retrigger pad/bass/air, start arp on the new chord.
    if fic == 0 then
        chord_idx = (chord_idx % #chords) + 1
        local c = chords[chord_idx]
        for i, note in ipairs(c.pad) do
            opl3.note(i - 1, note)
        end
        opl3.note(3, c.bass)             -- bass root
        opl3.note(5, c.pad[1] + 12)      -- air pad: root an octave up
        arp_step = 0
    end

    -- Amplitude envelope: rewrite carrier TL on every enveloped channel
    -- each frame so the held chord swells in, sustains, then fades out
    -- before the next chord's key-on. Five port writes (~25 µs total).
    local tl = env_tl[fic]
    for i = 1, #ENV_TL_REGS do
        opl3.reg(ENV_TL_REGS[i], tl)
    end

    -- Bell arp: one note every FRAMES_PER_ARP frames, cycling through
    -- the current chord's `arp` list. Not enveloped (already plucky).
    if (frame - 1) % FRAMES_PER_ARP == 0 then
        local arp = chords[chord_idx].arp
        arp_step = arp_step + 1
        opl3.note(4, arp[((arp_step - 1) % #arp) + 1])
    end

    back:fill(BLACK)

    -- Faint dark-blue grid for depth reference.
    for x = 0, W - 1, 40 do back:vline(x, 0, H, GRID_COL) end
    for y = 0, H - 1, 40 do back:hline(0, y, W, GRID_COL) end

    -- Project + draw stars.
    for i = 1, NSTARS do
        local z = sz[i] - SPEED
        if z <= 0 then
            sx[i] = math.random(-SXY, SXY)
            sy[i] = math.random(-SXY, SXY)
            z     = ZMAX
        end
        sz[i] = z
        local px = CX + (sx[i] * 128) // z
        local py = CY + (sy[i] * 128) // z
        if px >= 0 and px < W and py >= 0 and py < H then
            if z < 150 then
                back:rect(px - 1, py - 1, 3, 3, star_pal[1])
            elseif z < 250 then
                back:pixel(px,     py,     star_pal[1])
                back:pixel(px + 1, py,     star_pal[2])
                back:pixel(px,     py + 1, star_pal[2])
            elseif z < 350 then
                back:pixel(px, py, star_pal[3])
            else
                back:pixel(px, py, star_pal[4])
            end
        end
    end

    back:text(W // 2 - 24, 6,      "YW5OS",                TITLE_COL, BLACK)
    back:text(W - 48,      6,      chords[chord_idx].name, CHORD_COL, BLACK)
    back:text(4,           H - 12, "frame " .. frame,      DIM_COL,   BLACK)

    screen:present(back)
    pacer:wait()
end
