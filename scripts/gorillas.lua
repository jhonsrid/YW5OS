-- gorillas.lua — yw5os Lua take on GORILLAS.BAS (MS-DOS 5).
--
-- Two gorillas, randomly generated buildings, wind, gravity,
-- destructible terrain. Each turn you enter angle (0-180, degrees from
-- horizontal pointing toward the opponent) and velocity (1-200), the
-- banana flies in a parabolic arc with wind-induced horizontal drift.
-- Hits on the opposing gorilla score; first to 3 wins. Hits on
-- buildings carve craters into the terrain.
--
-- Run with: lua /scripts/gorillas.lua

local vga, kbd, opl3 = yw5os.vga, yw5os.kbd, yw5os.opl3
local W, H = 320, 200

local screen = vga.open()
local back   = vga.surface(W, H)

-- ---- palette ----------------------------------------------------

local SKY      = vga.rgb332(64,  96, 192)
local SUN      = vga.rgb332(255, 224, 64)
local SUN_DOT  = vga.rgb332(0,   0,   0)
local TEXT_FG  = vga.rgb332(255, 255, 255)
local TEXT_BG  = vga.rgb332(0,   0,   96)
local GORILLA  = vga.rgb332(96,  64,  32)
local BANANA   = vga.rgb332(255, 255, 0)
local EXPL     = vga.rgb332(255, 128, 0)
local BUILDING = {
    vga.rgb332(192, 96,  96),
    vga.rgb332(96,  128, 192),
    vga.rgb332(192, 192, 96),
}
local WIN_LIT  = vga.rgb332(255, 255, 128)
local WIN_DARK = vga.rgb332(64,  32,  32)

-- ---- gorilla sprite (8 wide, 12 tall) ---------------------------

local SPRITE = {
    "..XXXX..",
    ".XXXXXX.",
    ".X.XX.X.",
    ".XXXXXX.",
    "XXXXXXXX",
    "XXXXXXXX",
    "XX.XX.XX",
    "XX.XX.XX",
    ".XXXXXX.",
    "XX....XX",
    "XX....XX",
    "XX....XX",
}
local SW, SH = 8, #SPRITE

-- Tumbling banana sprite -- 4 rotation frames cycled while in flight.
-- 5x5 each. The banana colour is used by probe() as "sky" so the
-- trail doesn't self-collide.
local BANANA_FRAMES = {
    {   -- curve right  ")"
        "XX...",
        ".XX..",
        "..XX.",
        ".XX..",
        "XX...",
    },
    {   -- arc up       "U"
        "X...X",
        "X...X",
        ".X.X.",
        ".X.X.",
        "..X..",
    },
    {   -- curve left   "("
        "...XX",
        "..XX.",
        ".XX..",
        "..XX.",
        "...XX",
    },
    {   -- arc down     "∩"
        "..X..",
        ".X.X.",
        ".X.X.",
        "X...X",
        "X...X",
    },
}
local BFW, BFH = 5, 5

local function draw_gorilla(s, x, y)
    for j = 1, SH do
        local row = SPRITE[j]
        for i = 1, SW do
            if row:sub(i, i) == "X" then
                s:pixel(x + i - 1, y + j - 1, GORILLA)
            end
        end
    end
end

-- ---- sound (OPL3 FM) --------------------------------------------
-- 5 voices set up once at script start; each game event triggers a
-- single MIDI note on its channel. The voices' built-in envelopes
-- handle decay, so we don't need to busy-wait for note-off.

opl3.voice{                                     -- ch 0: launch (bright pluck)
    ch=0, op={0,3}, mult={2,1}, tl={0x10,0x00},
    ar_dr={0xF4,0x66}, sl_rr={0x04,0x14},
    fbcnt=0x35, vib={false,false},
}
opl3.voice{                                     -- ch 1: flying (sustained whoosh)
    ch=1, op={1,4}, mult={1,1}, tl={0x20,0x18},
    ar_dr={0x84,0x84}, sl_rr={0x88,0x33},
    fbcnt=0x32, vib={true,true},
}
opl3.voice{                                     -- ch 2: building hit (low thud)
    ch=2, op={2,5}, mult={1,1}, tl={0x00,0x00},
    ar_dr={0xF1,0x66}, sl_rr={0x12,0x14},
    fbcnt=0x37, vib={true,true},
}
opl3.voice{                                     -- ch 3: sun hit (high "ouch")
    ch=3, op={6,9}, mult={4,3}, tl={0x10,0x00},
    ar_dr={0xF8,0x77}, sl_rr={0x33,0x33},
    fbcnt=0x36, vib={true,true},
}
opl3.voice{                                     -- ch 4: gorilla hit (big boom)
    ch=4, op={7,10}, mult={1,1}, tl={0x00,0x00},
    ar_dr={0xF1,0x44}, sl_rr={0x00,0x18},
    fbcnt=0x37, vib={true,true},
}

local function snd_launch()       opl3.note(0, 72) end   -- C5 pluck
local function snd_fly_start()    opl3.note(1, 50) end   -- D3 sustained
local function snd_fly_stop()     opl3.keyoff(1)    end
local function snd_hit_building() opl3.note(2, 36) end   -- C2 low boom
local function snd_hit_sun()      opl3.note(3, 96) end   -- C7 bright
local function snd_hit_gorilla()  opl3.note(4, 30) end   -- F#1 deep boom

-- ---- buildings --------------------------------------------------

local function generate_buildings()
    local list = {}
    local x = 0
    while x < W do
        local w = math.random(28, 48)
        if x + w > W then w = W - x end
        if w < 16 then break end
        local h = math.random(50, 130)
        list[#list + 1] = {
            x = x, y = H - h, w = w, h = h,
            color = BUILDING[math.random(1, #BUILDING)],
        }
        x = x + w
    end
    return list
end

local function place_gorillas(buildings)
    -- Gorillas perch on top of the second building from each side.
    local n = #buildings
    local li = (n >= 4) and 2 or 1
    local ri = (n >= 4) and (n - 1) or n
    local lb, rb = buildings[li], buildings[ri]
    return {
        {x = lb.x + lb.w // 2 - SW // 2, y = lb.y - SH, alive = true},
        {x = rb.x + rb.w // 2 - SW // 2, y = rb.y - SH, alive = true},
    }
end

-- ---- rendering --------------------------------------------------

-- Bottom 12px of the screen is the input/status panel.
local PANEL_H = 12
local PANEL_Y = H - PANEL_H

local function draw_turn_arrow(s, g, color)
    -- Small downward-pointing arrow above the active gorilla.
    --   ..X..
    --   ..X..
    --   ..X..
    --   XXXXX   <- arrowhead, filled
    --   .XXX.
    --   ..X..   <- tip
    local cx  = g.x + SW // 2
    local top = g.y - 9
    if top < 0 then top = 0 end
    s:vline(cx,     top,     3, color)
    s:hline(cx - 2, top + 3, 5, color)
    s:hline(cx - 1, top + 4, 3, color)
    s:pixel(cx,     top + 5,    color)
end

-- Cached scene state so input callbacks can re-render without re-passing
-- everything. Set by the main loop before each turn.
local scene = {}

local function render(prompt, entered)
    back:fill(SKY)

    -- Sun (decorative). Switches to a disgruntled "X eyes" + frown
    -- when scene.sun_ouch is set (banana hit the sun this turn).
    back:circle(W // 2, 24, 10, SUN, true)
    if scene.sun_ouch then
        -- X eyes
        back:pixel(W // 2 - 4, 21, SUN_DOT)
        back:pixel(W // 2 - 2, 23, SUN_DOT)
        back:pixel(W // 2 - 4, 23, SUN_DOT)
        back:pixel(W // 2 - 2, 21, SUN_DOT)
        back:pixel(W // 2 + 2, 21, SUN_DOT)
        back:pixel(W // 2 + 4, 23, SUN_DOT)
        back:pixel(W // 2 + 2, 23, SUN_DOT)
        back:pixel(W // 2 + 4, 21, SUN_DOT)
        -- Frown (upside-down arc)
        back:hline(W // 2 - 2, 28, 5, SUN_DOT)
        back:pixel(W // 2 - 3, 27, SUN_DOT)
        back:pixel(W // 2 + 3, 27, SUN_DOT)
    else
        back:pixel(W // 2 - 3, 22, SUN_DOT)
        back:pixel(W // 2 + 3, 22, SUN_DOT)
        back:hline(W // 2 - 2, 28, 5, SUN_DOT)
    end

    -- Buildings + windows.
    if scene.buildings then
        for _, b in ipairs(scene.buildings) do
            back:rect(b.x, b.y, b.w, b.h, b.color)
            for wy = b.y + 5, b.y + b.h - 8, 10 do
                for wx = b.x + 3, b.x + b.w - 6, 7 do
                    local lit = ((wx + wy) % 13) < 7
                    back:rect(wx, wy, 3, 5, lit and WIN_LIT or WIN_DARK)
                end
            end
        end
    end

    -- Carve craters into the terrain (drawn as sky).
    if scene.craters then
        for _, c in ipairs(scene.craters) do
            back:circle(c.x, c.y, c.r, SKY, true)
        end
    end

    -- Gorillas + turn indicator.
    if scene.gorillas then
        for i, g in ipairs(scene.gorillas) do
            if g.alive then
                draw_gorilla(back, g.x, g.y)
                if scene.current == i and not scene.banana then
                    draw_turn_arrow(back, g, BANANA)
                end
            end
        end
    end

    -- Banana with tumbling frame.
    if scene.banana then
        local frame  = BANANA_FRAMES[((scene.banana.frame or 0) % 4) + 1]
        local origin_x = scene.banana.x - BFW // 2
        local origin_y = scene.banana.y - BFH // 2
        for j = 1, BFH do
            local row = frame[j]
            for i = 1, BFW do
                if row:sub(i, i) == "X" then
                    back:pixel(origin_x + i - 1, origin_y + j - 1, BANANA)
                end
            end
        end
    end

    -- Explosion burst (one-shot, cleared by main loop next turn).
    if scene.burst then
        back:circle(scene.burst.x, scene.burst.y, 14, EXPL, true)
    end

    -- Wind indicator (right side of panel). Direction shown by which
    -- side the arrows are on, so the "-" in a negative number can't
    -- be mistaken for a wind sign. Suppressed entirely when scene.wind
    -- is nil (e.g. the end-of-match screen) so it doesn't crowd the
    -- final message.
    local wlabel = nil
    if scene.wind ~= nil then
        if scene.wind == 0 then
            wlabel = "wind: calm"
        elseif scene.wind > 0 then
            wlabel = "wind: " .. tostring(scene.wind) .. " >>>"
        else
            wlabel = "wind: <<< " .. tostring(-scene.wind)
        end
    end

    -- Bottom input panel.
    back:rect(0, PANEL_Y, W, PANEL_H, TEXT_BG)
    if prompt then
        back:text(4, PANEL_Y + 5, prompt .. (entered or "") .. "_", TEXT_FG, TEXT_BG)
    elseif scene.msg then
        back:text(4, PANEL_Y + 5, scene.msg, TEXT_FG, TEXT_BG)
    end
    if wlabel then
        back:text(W - #wlabel * 8 - 4, PANEL_Y + 5, wlabel, TEXT_FG, TEXT_BG)
    end

    screen:present(back)
end

-- ---- input (echo onto graphics) ---------------------------------

-- Read a line via raw keyboard. Re-renders the entire scene each
-- keystroke so the prompt always reaches the framebuffer.
local function read_line_raw(prompt, maxlen)
    maxlen = maxlen or 12
    local s = ""
    render(prompt, s)
    while true do
        local c = kbd.getc()
        if not c then return s end
        if c == 13 or c == 10 then
            return s
        elseif c == 8 or c == 127 then
            if #s > 0 then
                s = s:sub(1, -2)
                render(prompt, s)
            end
        elseif c == 3 then
            return s
        elseif c >= 0x20 and c < 0x7F and #s < maxlen then
            s = s .. string.char(c)
            render(prompt, s)
        end
    end
end

local function ask_number(prompt, lo, hi, default)
    while true do
        local s = read_line_raw(prompt)
        if s == "" and default then return default end
        local n = tonumber(s)
        if n and n >= lo and n <= hi then return n end
        scene.msg = string.format("Out of range (%d-%d). Press any key.", lo, hi)
        render()
        kbd.getc()
    end
end


-- ---- physics / collision ---------------------------------------

-- Returns the kind of collision and (for gorilla) the index.
--   "sky"      -- background, no collision
--   "building" -- terrain pixel
--   "gorilla", i
--   "sun"      -- banana hit the sun (no scoring, but funny)
--   "oob"      -- left/right/below screen
local SUN_X, SUN_Y, SUN_R = W // 2, 24, 10
local function probe(bx, by, gorillas)
    if bx < 0 or bx >= W or by >= H then return "oob" end
    -- Sun: proximity check against centre (avoids issues with the
    -- sun's drawn "face" pixels confusing pixel-readback).
    local dxs, dys = bx - SUN_X, by - SUN_Y
    if dxs * dxs + dys * dys <= SUN_R * SUN_R then
        return "sun"
    end
    for i, g in ipairs(gorillas) do
        if g.alive and bx >= g.x and bx < g.x + SW
                   and by >= g.y and by < g.y + SH then
            return "gorilla", i
        end
    end
    if by < 0 then return "sky" end
    local p = back:get(bx, by)
    if p == SKY or p == BANANA then return "sky" end
    return "building"
end

local function explosion_anim(cx, cy)
    -- Stash crater details for render() to draw the orange burst as
    -- part of the scene. No back:circle/present here -- doing both a
    -- full render() AND a separate present back-to-back was correlated
    -- with the "stuck on BOOM" symptom. Single render path is simpler
    -- and the burst still appears.
    scene.banana = nil
    scene.msg    = "BOOM!"
    scene.burst  = {x = cx, y = cy}
    render()
end

-- Animate banana flight; returns "p1_dead", "p2_dead", or "miss".
-- Each "frame" of physics covers dt seconds of motion, but the actual
-- displacement (vx*dt, vy*dt) can easily exceed 4 pixels at common
-- velocities -- one probe per frame would tunnel through narrow walls
-- (the issue with "fires upward through buildings"). We sample along
-- the chord from old to new position in 1-pixel substeps so any solid
-- pixel in the path counts as a hit.
local function fly(buildings, craters, gorillas, wind, scores, x0, y0, vx, vy)
    local x, y = x0, y0
    local dt = 0.05
    local g  = 9.8 * 2     -- softer gravity so angle has visible influence
    local pacer = vga.pacer(30)
    local steps_clear = 0
    local banana_frame = 0
    snd_launch()
    snd_fly_start()
    while true do
        local nx = x + vx * dt
        local ny = y + vy * dt
        vy = vy + g * dt
        vx = vx + wind * 0.3 * dt
        -- Number of substeps so each step is ~1 px.
        local dx, dy = nx - x, ny - y
        local dist = math.sqrt(dx * dx + dy * dy)
        local substeps = math.max(1, math.ceil(dist))
        local hit_kind, hit_who, hit_x, hit_y
        for k = 1, substeps do
            local t = k / substeps
            local sx = x + dx * t
            local sy = y + dy * t
            local bx, by = math.floor(sx + 0.5), math.floor(sy + 0.5)
            local kind, who = probe(bx, by, gorillas)
            if kind == "oob" then snd_fly_stop(); return "miss" end
            if (kind == "gorilla" or kind == "building" or kind == "sun")
               and steps_clear > 4 then
                hit_kind, hit_who, hit_x, hit_y = kind, who, bx, by
                break
            end
            if kind == "sky" then steps_clear = steps_clear + 1 end
        end
        if hit_kind == "gorilla" then
            snd_fly_stop()
            snd_hit_gorilla()
            gorillas[hit_who].alive = false
            explosion_anim(hit_x, hit_y)
            return hit_who == 1 and "p1_dead" or "p2_dead"
        elseif hit_kind == "sun" then
            snd_fly_stop()
            snd_hit_sun()
            scene.banana   = nil
            scene.sun_ouch = true
            scene.msg      = "Ouch!  You hit the sun -- turn ends"
            render()
            for _ = 1, 80000 do end       -- brief hold so the ouch is visible
            return "miss"
        elseif hit_kind == "building" then
            snd_fly_stop()
            snd_hit_building()
            craters[#craters + 1] = {x = hit_x, y = hit_y, r = 8}
            explosion_anim(hit_x, hit_y)
            return "miss"
        end
        x, y = nx, ny
        local bx, by = math.floor(x + 0.5), math.floor(y + 0.5)
        banana_frame = banana_frame + 1
        scene.banana = {x = bx, y = by, frame = banana_frame}
        scene.msg    = "Banana in flight..."
        render()
        pacer:wait()
    end
end

-- ---- main loop --------------------------------------------------

math.randomseed(os.time() + os.clock() * 1000)

local scores = {0, 0}
local current = 1

while scores[1] < 1 and scores[2] < 1 do
    scene.buildings = generate_buildings()
    scene.craters   = {}
    scene.gorillas  = place_gorillas(scene.buildings)
    scene.wind      = math.random(-12, 12)
    scene.scores    = scores
    scene.banana    = nil

    while scene.gorillas[1].alive and scene.gorillas[2].alive do
        scene.current  = current
        scene.burst    = nil
        scene.sun_ouch = false
        scene.msg      = "Player " .. current .. "'s turn"
        render()

        -- Drain any stale keystrokes the user pressed during the
        -- previous banana flight; otherwise prompts race past invisibly.
        while kbd.peek() do end

        local angle    = ask_number(string.format("P%d angle: ",    current), 0, 180, 45)
        local velocity = ask_number(string.format("P%d velocity: ", current), 1, 200, 60)

        local rad = angle * math.pi / 180.0
        local dir = (current == 1) and 1 or -1
        local vx  = velocity * math.cos(rad) * dir
        local vy  = -velocity * math.sin(rad)

        local g = scene.gorillas[current]
        local x0 = g.x + SW // 2 + 6 * dir
        local y0 = g.y - 1

        local res = fly(scene.buildings, scene.craters, scene.gorillas,
                        scene.wind, scores, x0, y0, vx, vy)

        if res == "p1_dead" then
            scores[2] = scores[2] + 1
        elseif res == "p2_dead" then
            scores[1] = scores[1] + 1
        end

        current = (current == 1) and 2 or 1
    end

end

local winner = (scores[1] >= 1) and 1 or 2
scene.current = 0
scene.banana  = nil
scene.wind    = nil
scene.msg = string.format("PLAYER %d WINS!  Press any key to exit.", winner)
render()
while kbd.peek() do end
kbd.getc()
