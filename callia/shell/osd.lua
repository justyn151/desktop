-- The OSD: a pill near the bottom of the focused screen when the volume,
-- the microphone or the brightness changes, from the keys, the bar, the
-- mixer or anything else. It slips away after a moment.

local ui = require "ui"
local seconds = 1.5 -- How long it stays after the last change.

local icons = {
  volume = { "volume_mute", "volume_down", "volume_up" }, volume_off = "volume_off",
  mic = "mic", mic_off = "mic_off",
  brightness = { "brightness_low", "brightness_medium", "brightness_high" },
}

-- What it shows: kind is "volume", "microphone" or "brightness".
local shown = state(false)
local kind = state("volume")
local level = state(0)   -- 0 to 100.
local muted = state(false)
local hide

local function show(what, percent, off)
  kind.value, level.value, muted.value = what, percent, off
  shown.value = true
  if hide then hide:stop() end
  hide = callia.after(seconds, function() shown.value = false end)
end

-- Changes only: the first value of each (at the start) isn't one.
callia.on_change(function() return audio.output.volume end, function(now, before)
  if now and before then show("volume", math.floor(now * 100 + 0.5), audio.output.muted) end
end)
callia.on_change(function() return audio.output.muted end, function(now, before)
  if now ~= nil and before ~= nil then
    show("volume", math.floor((audio.output.volume or 0) * 100 + 0.5), now)
  end
end)
callia.on_change(function() return audio.input.muted end, function(now, before)
  if now ~= nil and before ~= nil then show("microphone", 0, now) end
end)
callia.on_change(function() return brightness.percent end, function(now, before)
  if now and before then show("brightness", now, false) end
end)

local function icon()
  local p = level.value
  if kind.value == "microphone" then return muted.value and icons.mic_off or icons.mic end
  if kind.value == "brightness" then return icons.brightness[p < 34 and 1 or p < 67 and 2 or 3] end
  if muted.value or p == 0 then return icons.volume_off end
  return icons.volume[p < 34 and 1 or p < 67 and 2 or 3]
end

local height = 64
local track_width = 232
local number_width = 58 -- Room for "100", right-aligned.
local width = 12 + track_width + 12 + number_width + 16

-- The level: Material 3 Expressive's large slider (40 px, the icon riding
-- in the filled end), the number beside it in the narrow rounded digits.
local function level_row()
  local p = math.min(level.value, 100)
  local off = muted.value
  return Row {
    id = "level", gap = 12, align = "center",
    enter = { opacity = 0 }, exit = { opacity = 0 },
    ui.slider { id = "track", size = "large", width = track_width, value = off and 0 or p / 100, icon = icon() },
    Row {
      width = number_width, justify = "end", align = "center",
      off and ui.text("Muted", { size = 15, weight = "semibold", color = style.on_variant })
        or ui.roll { tostring(level.value), id = "number", font = style.font, size = 30, weight = 650, stretch = 70,
                     round = 100, color = style.on_surface },
    },
  }
end

-- The microphone: a badge, a cookie when it's on and a circle when off.
local function mic_row()
  local off = muted.value
  return Row {
    id = "mic", gap = 14, align = "center", padding = { 0, 6 }, grow = 1,
    enter = { opacity = 0 }, exit = { opacity = 0 },
    Box {
      width = 44, height = 44, justify = "center", align = "center",
      shape = off and "circle" or "cookie9",
      background = off and style.container_high or style.primary,
      animate = { shape = style.morph, background = style.soft },
      Icon { icon(), size = 22, fill = 1, color = off and style.on_variant or style.on_primary },
    },
    ui.text(off and "Microphone off" or "Microphone on", { size = 16, weight = "semibold" }),
  }
end

return Layer {
  layer = "overlay",
  anchor = "bottom",
  output = "focused",
  margin = { 0, 0, 56, 0 },
  width = width + 60, height = height + 60,  -- Room for the shadow.
  input = false,
  namespace = "callia-osd",
  visible = function() return shown.value end,
  align = "center",

  Row {
    id = "pill",
    width = width, height = height,
    padding = { 0, 16, 0, 12 }, align = "center",
    radius = style.round(height / 2),
    background = style.container,
    shadow = style.shadow_high,
    enter = { opacity = 0, translate_y = 24, scale = 0.9 },
    exit = { opacity = 0, translate_y = 16, scale = 0.94 },
    animate = {
      opacity = ease { duration = 0.16 },
      translate_y = style.slide,
      scale = style.slide,
    },
    function() return kind.value == "microphone" and mic_row() or level_row() end,
  },
}
