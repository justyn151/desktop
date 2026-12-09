-- What's playing, in its cover's colours: the card the dashboard and the
-- island show, and the island's compact form.
--
--   local player = require "player"
--   player.card { width = 372 }      -- In a build; nil when nothing plays.
--   player.compact { height = 34 }   -- Cover, title, a few dancing bars.
--   player.showing("dashboard", true) -- While shown: samples the sound.
--
-- The timeline: a wave that swells with the sound, over bars of the last
-- couple of seconds' level, glowing up to where the track is. Drag it to
-- seek; a thin handle stands where it is. Play and pause: a cookie that turns while it plays, a circle when
-- paused.

local ui = require "ui"
local player = {}

-- A title on one line: a marquee when it doesn't fit, cut with "…" with
-- reduced motion.
local function one_line(options)
  if style.reduced_motion then options.wrap, options.max_lines = true, 1
  else options.marquee = true end
  return options
end

local BARS = 40
local levels = {} -- The output's level, oldest first, sampled 20 times a second.
for i = 1, BARS do levels[i] = 0 end
local tick = state(0) -- A new sample.
local spin = state(0) -- The play button's turns, a second each.

-- Sampling only while something shows the card.
local users = {}
local sampling = false
function player.showing(who, on)
  users[who] = on or nil
  -- [animation] waves = false: the bars and the wave stand still, so no sampling.
  sampling = next(users) ~= nil and style.animation.waves
end

local meter_id
callia.every(1, function()
  if not sampling then return end
  meter_id = nil
  for _, o in ipairs(audio.outputs()) do
    if o.default then meter_id = o.meter end
  end
  if media.playing then spin.value = spin.value + 1 end
end)

local quiet = 0 -- Samples in a row at nothing: past BARS, nothing moves, so nothing builds.
local average = 0 -- The level over the last second or so: a beat is what rises above it.
callia.every(0.05, function()
  if not sampling then return end
  local level = media.playing and meter_id and audio.meter(meter_id) or 0
  level = math.max(0, math.min(1, level))
  average = average * 0.93 + level * 0.07
  -- Half the level, and what rises above the average three times over:
  -- music's peaks stay near one level, and this makes its beats show.
  level = math.max(0, math.min(1, level * 0.45 + (level - average) * 3))
  quiet = level < 0.01 and quiet + 1 or 0
  if quiet > BARS then return end
  table.remove(levels, 1)
  levels[#levels + 1] = level
  tick.value = tick.value + 1
end)

local function recent()
  local sum = 0
  for i = BARS - 4, BARS do sum = sum + levels[i] end
  return sum / 5
end

local function mmss(seconds)
  seconds = math.floor(seconds or 0)
  return string.format("%d:%02d", seconds // 60, seconds % 60)
end

-- The cover's scheme, or the theme's.
function player.colors()
  local scheme = media.seed and callia.scheme(media.seed)
  return {
    background = scheme and scheme.surface_container_high or style.container_high,
    ink = scheme and scheme.on_surface or style.on_surface,
    muted = scheme and scheme.on_surface_variant or style.on_variant,
    accent = scheme and scheme.primary or style.primary,
    on_accent = scheme and scheme.on_primary or style.on_primary,
    track = scheme and scheme.secondary_container or style.secondary_container,
  }
end

local function progress()
  local length = media.length
  return (length and length > 0) and math.min(1, (media.position or 0) / length) or 0
end

-- The timeline: bars of the recent level under a wave, glowing to where it is.
local function timeline(width, c)
  return function()
    local _ = tick.value
    local done = progress()
    local playing = media.playing
    local gap = 2
    local bar_w = (width - gap * (BARS - 1)) / BARS
    local bars = {}
    for i = 1, BARS do
      local played = (i - 0.5) / BARS <= done
      local h = 3 + levels[i] * 22
      bars[i] = Box {
        width = bar_w, height = h, radius = style.round(bar_w / 2),
        background = callia.alpha(c.accent, played and 0.6 or 0.24),
        shadow = played and levels[i] > 0.15 and { blur = 10, color = callia.alpha(c.accent, 0.55 * levels[i]) } or nil,
        animate = { height = style.quick },
      }
    end
    return Box {
      id = "timeline", width = width, height = 30, justify = "center", align = "center",
      cursor = media.can_seek and "pointer" or nil,
      on_drag = media.can_seek and function(x) media.seek(math.max(0, math.min(1, x)) * media.length) end or nil,
      Row { width = width, height = 30, gap = gap, align = "center", bars },
      Wave {
        width = width, height = 16, progress = done, thickness = 4,
        amplitude = (playing and style.animation.waves) and (1.6 + recent() * 3.2) or 0,
        wavelength = 28, speed = (playing and style.animation.waves) and 0.5 or 0, color = c.accent, track = callia.alpha(c.track, 0.8),
        animate = { progress = style.quick, amplitude = style.slide },
      },
      -- Where it is: a thin upright handle, as the slider's.
      Box {
        width = 4, height = 26, radius = style.round(2), background = c.accent,
        translate_x = width * done - width / 2,
        shadow = playing and { blur = 8, color = callia.alpha(c.accent, 0.5) } or nil,
        pressed = { width = 2 },
        animate = { translate_x = style.quick, width = style.quick },
      },
    }
  end
end

-- Play and pause: a cookie turning while it plays, a circle when paused;
-- the icon stays upright.
local function play_button(size, c)
  return function()
    local playing = media.playing
    local turn = spin.value * 45
    return Box {
      id = "play", width = size, height = size, justify = "center", align = "center", cursor = "pointer",
      shape = playing and "cookie9" or "circle", background = c.accent, rotation = playing and turn or 0,
      shadow = playing and { blur = 14, color = callia.alpha(c.accent, 0.45) } or nil,
      hovered = { background = callia.mix(c.accent, c.on_accent, 0.1) }, pressed = { scale = 0.9 },
      animate = { shape = style.morph, background = style.soft, scale = style.quick,
                  rotation = ease { duration = 1, curve = "linear" } },
      on_click = function() media.play_pause() end,
      Icon { playing and "pause" or "play_arrow", size = math.floor(size * 0.5), fill = 1, color = c.on_accent,
             rotation = playing and -turn or 0, animate = { rotation = ease { duration = 1, curve = "linear" } } },
    }
  end
end

local function control(id, icon, click, enabled, c)
  return Box {
    id = id, width = 40, height = 40, radius = style.round(20), justify = "center", align = "center",
    cursor = enabled and "pointer" or nil, opacity = enabled and 1 or 0.38,
    hovered = enabled and { background = callia.alpha(c.ink, 0.08) } or nil,
    pressed = style.squeeze(20, 0.88), animate = { radius = style.quick, background = style.soft, scale = style.quick },
    on_click = enabled and click or nil,
    Icon { icon, size = 24, fill = 1, color = c.ink },
  }
end

-- The card. t: width (372), padding (14), radius (24), id.
function player.card(t)
  if not media.present or not media.title then return nil end
  t = t or {}
  local width, pad = t.width or 372, t.padding or 14
  local inner = width - 2 * pad
  local c = player.colors()
  local cover = 76
  local text_w = inner - cover - 14
  local radius = style.round(t.radius or 24)
  -- Behind the content, the cover itself, blown up and faint under the
  -- card's colour: the card carries the picture's grain and light.
  local wash = media.art and Box {
    self = "stretch", clip = true, radius = radius,
    -- A fixed size under the card's own, so the picture never sizes the
    -- card (its natural size is the cover's pixels); stretching fills the rest.
    Image { media.art, id = "wash:" .. media.art, width = width, height = t.height or 160, self = "stretch", fit = "cover",
            scale = 1.8, opacity = 0.35,
            enter = { opacity = 0 }, exit = { opacity = 0 }, animate = { opacity = style.soft } },
    Box { self = "stretch",
          gradient = { callia.alpha(c.background, 0.55), callia.alpha(c.background, 0.95), angle = 90 } },
  } or false
  return Box {
    id = t.id or "player", width = width, height = t.height, radius = radius, clip = true,
    background = c.background,
    enter = t.enter or { opacity = 0, scale = 0.96 }, exit = t.exit or { opacity = 0 },
    animate = { background = style.soft, opacity = style.soft, scale = style.quick },
    wash,
   Column {
    width = width, height = t.height, padding = pad, gap = 8, justify = t.height and "between" or nil,
    Row {
      gap = 14, align = "center",
      media.art and Image { media.art, width = cover, height = cover, radius = style.round(18), fit = "cover" }
        or Box { width = cover, height = cover, radius = style.round(18), justify = "center", align = "center",
                 background = c.track, Icon { "music_note", size = 34, fill = 1, color = c.accent } },
      Column {
        grow = 1, gap = 2,
        ui.fade_text(media.title, one_line { id = "player:title", size = 15, weight = "semibold", color = c.ink,
                                             max_width = text_w }),
        media.artist and ui.fade_text(media.artist, { id = "player:artist", size = 13, color = c.muted,
                                                      max_width = text_w, wrap = true, max_lines = 1 }) or false,
        media.player and ui.text(media.player, { size = 11, color = c.accent, weight = "medium" }) or false,
      },
    },
    timeline(inner, c),
    Row {
      align = "center", gap = 4,
      ui.text(mmss(media.position), { size = 11, color = c.muted }),
      Spacer {},
      control("previous", "skip_previous", function() media.previous() end, media.can_previous, c),
      play_button(52, c),
      control("next", "skip_next", function() media.next() end, media.can_next, c),
      Spacer {},
      ui.text(media.length and mmss(media.length) or "", { size = 11, color = c.muted }),
    },
   },
  }
end

-- A few bars dancing to the sound, for small places.
function player.bars(t)
  t = t or {}
  local count, h = t.count or 4, t.height or 14
  return function()
    local _ = tick.value
    local c = t.colors or player.colors()
    local list = {}
    for i = 1, count do
      local level = levels[BARS - (count - i) * 2] or 0
      list[i] = Box { width = 3, height = math.max(3, level * h), radius = style.round(1.5), background = c.accent,
                      animate = { height = style.quick } }
    end
    return Row { height = h, gap = 2, align = "center", list }
  end
end

-- The compact form: the cover, the title, bars dancing to the sound. t:
-- height, width (the title's most), id; pill = true draws its own
-- container in the cover's colours (the bar's; the island has its own);
-- fill = true washes it with the cover's colour from the left as the track
-- goes; cover_click = true makes the cover play and pause, a play mark over
-- it while paused. Whoever shows it calls player.showing(who, true), or the
-- bars stand still.
function player.compact(t)
  if not media.present or not media.title then return nil end
  t = t or {}
  local h = t.height or 34
  local c = player.colors()
  local size = h - 10
  local playing = media.playing
  local cover = Box {
    id = (t.id or "compact") .. ":cover", width = size, height = size, radius = style.round(size / 2), clip = true,
    justify = "center", align = "center", background = c.accent,
    cursor = t.cover_click and "pointer" or nil,
    pressed = t.cover_click and style.squeeze(size / 2, 0.9) or nil,
    animate = { scale = style.quick, radius = style.quick },
    on_click = t.cover_click and function(button) if button == "left" then media.play_pause() end end or nil,
    media.art and Image { media.art, width = size, height = size, fit = "cover",
                          opacity = (t.cover_click and not playing) and 0.45 or 1, animate = { opacity = style.soft } }
      or Icon { "music_note", size = math.floor(h * 0.4), fill = 1, color = c.on_accent },
    -- Paused: a play mark over the cover, so clicking it reads as playing again.
    t.cover_click and not playing and Icon { "play_arrow", id = (t.id or "compact") .. ":paused", size = math.floor(size * 0.6),
                                             fill = 1, color = media.art and c.ink or c.on_accent,
                                             enter = { opacity = 0, scale = 0.6 }, exit = { opacity = 0, scale = 0.6 } }
      or nil,
  }
  local content = Row {
    id = (t.id or "compact") .. ":content", self = "stretch",
    gap = 10, align = "center", height = h, padding = { 0, 14, 0, 5 },
    cover,
    ui.fade_text(media.title, one_line { id = (t.id or "compact") .. ":title", size = 13, weight = "semibold",
                                         color = c.ink, max_width = t.width or 220 }),
    player.bars { colors = c },
  }
  local fill
  if t.fill then
    -- Two parts sharing the width by how far the track is: the played part tinted.
    local done = progress()
    fill = Row {
      id = (t.id or "compact") .. ":fill", self = "stretch",
      -- Its leading edge round, as the pill's ends are.
      Box { grow = done, self = "stretch", background = callia.alpha(c.accent, 0.22),
            radius = { 0, style.round(h / 2), style.round(h / 2), 0 } },
      Box { grow = 1 - done },
    }
  end
  if not t.pill and not fill then return content end
  return Box {
    id = t.id, height = h, clip = true, radius = style.round(h / 2),
    background = t.pill and c.background or nil,
    animate = { background = style.soft, width = style.slide },
    fill or nil,
    content,
  }
end

return player
