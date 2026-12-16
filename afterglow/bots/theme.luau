-- SPDX-FileCopyrightText: 2026 Phosphor Works Team
-- SPDX-License-Identifier: GPL-3.0-or-later

-- The colors of the docks, from the theme of their window (Window.theme). This
-- is a copy of the theme module of the Agent Fleet package of Afterglow
-- (data/packages/agent-fleet/theme.luau), so the panel matches the docks of
-- Agent Fleet. Change both together. No color is the package's own: the
-- surfaces and the muted texts are mixes of the theme's foreground and
-- background, and the accent and the states are entries of its palette. A dark
-- theme gives its bright colors (8-15), a light one its normal colors (0-7),
-- as the rim and overview shaders take them. A text that is too faint on the
-- surfaces it sits on moves until it is readable: a gray toward the
-- foreground and past it, a hue to a lighter or darker shade.
local M = {}

export type Rgb = { r: number, g: number, b: number }

-- The roles of the docks: surfaces, texts and the accent.
export type Roles = {
    bar_bg: string,
    sidebar_bg: string,
    header_bg: string,
    surface: string,
    surface_hi: string,
    focused_bg: string,
    hover_bg: string,
    border: string,
    rule: string,
    text: string,
    text_strong: string,
    text_muted: string,
    text_subtle: string,
    accent: string,
    accent_dim: string,
    accent_bg: string,
    mux_fg: string,
    violet: string,
    mux_bg: string,
    danger_bg: string,
    danger_fg: string,
}

-- The colors of a state: a tinted badge (fg on bg), a solid one (solid_fg on
-- solid_bg) for the states that need attention, and the color of its text.
export type StateColors = { fg: string, bg: string, solid_fg: string, solid_bg: string, text: string }

export type Colors = {
    key: string,
    roles: Roles,
    states: { [string]: StateColors },
}

-- The least contrast of a text on the surfaces it sits on (WCAG 2), and of a
-- text that only hints, such as a count of hidden tabs.
M.TEXT_CONTRAST = 4.5
M.HINT_CONTRAST = 3.0

-- The colors of Afterglow's default theme, for a window whose snapshot has no
-- theme (an older host or a test). Afterglow gives each window its theme.
local DEFAULT_THEME = {
    foreground = "#d8d8d8",
    background = "#1c1c1c",
    palette = {
        "#1c1c1c", "#cc5555", "#55cc55", "#cdcd55", "#5455cb", "#cc55cc", "#7acaca", "#cccccc",
        "#555555", "#ff5555", "#55ff55", "#ffff55", "#5555ff", "#ff55ff", "#55ffff", "#ffffff",
    },
}

-- The palette entry of each hue, from 0 to 7.
local RED, GREEN, YELLOW, BLUE, MAGENTA = 1, 2, 3, 4, 5

-- "#rrggbb" as a color, or nil.
function M.parse(value: any): Rgb?
    if type(value) ~= "string" then
        return nil
    end
    local r, g, b = string.match(value, "^#(%x%x)(%x%x)(%x%x)$")
    if not r then
        return nil
    end
    return { r = tonumber(r, 16) :: number, g = tonumber(g, 16) :: number, b = tonumber(b, 16) :: number }
end

function M.hex(c: Rgb): string
    local function part(v: number): number
        return math.clamp(math.floor(v + 0.5), 0, 255)
    end
    return string.format("#%02x%02x%02x", part(c.r), part(c.g), part(c.b))
end

-- The way from @p a to @p b, at @p t from 0 (a) to 1 (b).
function M.mix(a: Rgb, b: Rgb, t: number): Rgb
    return { r = a.r + (b.r - a.r) * t, g = a.g + (b.g - a.g) * t, b = a.b + (b.b - a.b) * t }
end

-- The relative luminance of @p c (WCAG 2), 0 to 1.
function M.luminance(c: Rgb): number
    local function channel(v: number): number
        local s = math.clamp(v, 0, 255) / 255
        return if s <= 0.04045 then s / 12.92 else ((s + 0.055) / 1.055) ^ 2.4
    end
    return 0.2126 * channel(c.r) + 0.7152 * channel(c.g) + 0.0722 * channel(c.b)
end

-- The contrast ratio of @p a and @p b (WCAG 2), 1 to 21.
function M.contrast(a: Rgb, b: Rgb): number
    local la, lb = M.luminance(a), M.luminance(b)
    return (math.max(la, lb) + 0.05) / (math.min(la, lb) + 0.05)
end

-- @p color, moved toward @p toward by the smallest step of a tenth that gives
-- it @p least contrast on each of @p grounds. @p toward when no step does.
function M.readable(color: Rgb, grounds: { Rgb }, least: number, toward: Rgb): Rgb
    for step = 0, 10 do
        local c = M.mix(color, toward, step / 10)
        local ok = true
        for _, ground in ipairs(grounds) do
            if M.contrast(c, ground) < least then
                ok = false
                break
            end
        end
        if ok then
            return c
        end
    end
    return toward
end

-- Of @p a and @p b, the one with the most contrast on @p ground.
local function clearer(ground: Rgb, a: Rgb, b: Rgb): Rgb
    return if M.contrast(a, ground) >= M.contrast(b, ground) then a else b
end

-- The theme's colors, each one checked: a missing or malformed one takes the
-- color of the default theme.
local function themeColors(theme: any): (Rgb, Rgb, { Rgb }, string)
    local source = if type(theme) == "table" then theme else DEFAULT_THEME
    local fg = M.parse(source.foreground) or (M.parse(DEFAULT_THEME.foreground) :: Rgb)
    local bg = M.parse(source.background) or (M.parse(DEFAULT_THEME.background) :: Rgb)
    local palette: { Rgb } = {}
    local given = if type(source.palette) == "table" then source.palette else {}
    for i = 1, 16 do
        palette[i] = M.parse(given[i]) or (M.parse(DEFAULT_THEME.palette[i]) :: Rgb)
    end
    local parts = { M.hex(fg), M.hex(bg) }
    for i = 1, 16 do
        table.insert(parts, M.hex(palette[i]))
    end
    return fg, bg, palette, table.concat(parts, ",")
end

local cache: { [string]: Colors } = {}
local cacheSize = 0

-- The colors of the docks for @p theme, a Window.theme: the same table for the
-- same colors.
function M.derive(theme: any): Colors
    local fg, bg, palette, key = themeColors(theme)
    local made = cache[key]
    if made then
        return made
    end

    local dark = M.luminance(bg) < M.luminance(fg)
    -- The entry of a hue that stands out on the background.
    local function hue(normal: number): Rgb
        return palette[normal + (if dark then 8 else 0) + 1]
    end
    local function tint(t: number): Rgb
        return M.mix(bg, fg, t)
    end

    local sidebar = tint(0.03)
    local bar = tint(0.045)
    local header = tint(0.07)
    local surface = tint(0.11)
    local surfaceHi = tint(0.17)
    local hover = tint(0.22)
    -- A color that is still too faint at the foreground goes on toward white
    -- on a dark theme and toward black on a light one. A hue goes there
    -- directly: it keeps its hue, which a move toward the foreground of a
    -- theme with a gray foreground would take away.
    local far: Rgb = if dark then { r = 255, g = 255, b = 255 } else { r = 0, g = 0, b = 0 }
    -- The grounds that the texts sit on: the docks, the rows under the
    -- pointer and, once the accent is known, the focused rows.
    local grounds = { sidebar, bar, header, surface, surfaceHi, hover }
    local function hueText(c: Rgb, least: number?): Rgb
        return M.readable(c, grounds, least or M.TEXT_CONTRAST, far)
    end
    local focused = M.mix(surface, hueText(hue(BLUE)), 0.12)
    table.insert(grounds, focused)
    -- A gray text: toward the foreground, then past it.
    local function text(c: Rgb, least: number?): Rgb
        local want = least or M.TEXT_CONTRAST
        return hueText(M.readable(c, grounds, want, fg), want)
    end
    -- Past the foreground, away from the background.
    local strong = text(M.mix(fg, bg, -0.15))

    local accent = hueText(hue(BLUE))
    local violet = hueText(hue(MAGENTA))
    local accentBg = M.mix(bg, accent, 0.16)
    local violetBg = M.mix(bg, violet, 0.16)
    -- The accent and violet texts also sit on their own tints.
    accent = M.readable(accent, { accentBg }, M.TEXT_CONTRAST, far)
    violet = M.readable(violet, { violetBg }, M.TEXT_CONTRAST, far)

    local function state(raw: Rgb): StateColors
        local fgColor = hueText(raw)
        local tinted = M.mix(bg, raw, 0.16)
        local ink = clearer(raw, bg, fg)
        local other = if ink == bg then fg else bg
        -- Toward the other of the two, then on to black or white, away from the ink.
        local away: Rgb = if M.luminance(ink) > M.luminance(other)
            then { r = 0, g = 0, b = 0 }
            else { r = 255, g = 255, b = 255 }
        local solid = M.readable(raw, { ink }, M.TEXT_CONTRAST, other)
        solid = M.readable(solid, { ink }, M.TEXT_CONTRAST, away)
        return {
            fg = M.hex(M.readable(fgColor, { tinted }, M.TEXT_CONTRAST, far)),
            bg = M.hex(tinted),
            solid_fg = M.hex(ink),
            solid_bg = M.hex(solid),
            text = M.hex(fgColor),
        }
    end

    local muted = text(tint(0.65))
    local subtle = text(tint(0.5), M.HINT_CONTRAST)
    local errorColors = state(hue(RED))

    local roles: Roles = {
        bar_bg = M.hex(bar),
        sidebar_bg = M.hex(sidebar),
        header_bg = M.hex(header),
        surface = M.hex(surface),
        surface_hi = M.hex(surfaceHi),
        focused_bg = M.hex(focused),
        hover_bg = M.hex(hover),
        border = M.hex(tint(0.2)),
        rule = M.hex(tint(0.13)),
        text = M.hex(text(fg)),
        text_strong = M.hex(strong),
        text_muted = M.hex(muted),
        text_subtle = M.hex(subtle),
        accent = M.hex(accent),
        accent_dim = M.hex(M.mix(bg, accent, 0.35)),
        accent_bg = M.hex(accentBg),
        mux_fg = M.hex(violet),
        violet = M.hex(violet),
        mux_bg = M.hex(violetBg),
        danger_bg = errorColors.solid_bg,
        danger_fg = errorColors.solid_fg,
    }
    local states: { [string]: StateColors } = {
        working = state(hue(BLUE)),
        blocked = state(hue(YELLOW)),
        done = state(hue(GREEN)),
        error = errorColors,
        idle = {
            fg = M.hex(muted),
            bg = M.hex(surface),
            solid_fg = M.hex(text(fg)),
            solid_bg = M.hex(surfaceHi),
            text = M.hex(subtle),
        },
    }
    made = { key = key, roles = roles, states = states }
    -- A few themes at once: the windows' and the ones they had.
    if cacheSize >= 16 then
        cache = {}
        cacheSize = 0
    end
    cache[key] = made
    cacheSize += 1
    return made
end

return M
