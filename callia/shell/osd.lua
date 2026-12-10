-- The OSD: a pill near the bottom of the focused screen when the volume,
-- the microphone or the brightness changes, from the keys, the bar, the
-- mixer or anything else. It slips away after a moment, unless the pointer
-- is on it: then it stays, its slider drags, and for the volume it opens
-- upward from its edge into more: the microphone, the app that's playing,
-- and the outputs to choose from.

local ui = require "ui"
local transient = ui.motion("transient", { edge = "bottom", distance = 24 }) -- Up from the bottom, and back down.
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
local held = state(false) -- The pointer's on it: it stays, and opens.

local function arm()
  if hide then hide:stop() end
  hide = callia.after(seconds, function() if not held.value then shown.value = false end end)
end

local function show(what, percent, off)
  kind.value, level.value, muted.value = what, percent, off
  shown.value = true
  arm()
end

local function hover(inside)
  held.value = inside
  if not inside then arm() end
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

local device_icons = { speaker = "speaker", headphones = "headphones", headset = "headset_mic",
                       hdmi = "settings_input_hdmi", bluetooth = "bluetooth" }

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
    ui.slider { id = "track", size = "large", width = track_width, value = off and 0 or p / 100, icon = icon(),
                on_change = function(v)
                  if kind.value == "brightness" then brightness.set(math.max(1, math.floor(v * 100 + 0.5)))
                  else audio.set_volume(v) if muted.value and v > 0 then audio.set_muted(false) end end
                end },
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

-- More, while the pointer's on it: each a small slider with its icon,
-- which mutes.
local function small(id, icon_name, label, value, off, on_change, on_mute)
  return Row {
    id = id, gap = 10, align = "center",
    Box {
      id = id .. ":mute", width = 36, height = 36, justify = "center", align = "center", cursor = "pointer",
      shape = off and "circle" or "cookie9",
      background = off and style.container_high or style.secondary_container,
      hovered = { scale = 1.02 }, pressed = { scale = 0.95 },
      animate = { shape = style.morph, background = style.soft, scale = style.quick },
      on_click = on_mute,
      Icon { icon_name, size = 18, fill = 1, color = off and style.on_variant or style.on_secondary_container },
    },
    Column {
      gap = 4, grow = 1, align = "stretch",
      ui.text(label, { size = 12, weight = "medium", color = style.on_variant, marquee = true,
                       max_width = width - 28 - 46 }),
      ui.slider { id = id .. ":slider", width = width - 28 - 46, value = off and 0 or value,
                  on_change = on_change },
    },
  }
end

local function playing_stream()
  for _, s in ipairs(audio.streams()) do
    if s.playing and s.adjustable then return s end
  end
end

local function more()
  if not held.value or kind.value ~= "volume" then return nil end
  local rows = { id = "more", gap = 12, align = "stretch", padding = { 4, 0, 6, 0 },
                 enter = { opacity = 0, translate_y = 12 }, exit = { opacity = 0 },
                 animate = { opacity = style.fade, translate_y = style.slide } }
  if audio.input.present then
    rows[#rows + 1] = small("mic", audio.input.muted and icons.mic_off or icons.mic, "Microphone",
                            audio.input.volume or 0, audio.input.muted,
                            function(v) audio.set_input_volume(v) end,
                            function() audio.toggle_input_muted() end)
  end
  local s = playing_stream()
  if s then
    rows[#rows + 1] = small("app", "music_note", s.app ~= "" and s.app or s.title, s.volume or 0, s.muted,
                            function(v) audio.set_level("stream", s.id, v) end,
                            function() audio.set_mute("stream", s.id) end)
  end
  -- The outputs, when there's a choice: the one in use filled.
  local outputs = audio.outputs()
  if #outputs > 1 then
    local list = { gap = 2, align = "stretch" }
    for i, o in ipairs(outputs) do
      if i > 4 then break end
      list[#list + 1] = Row {
        id = "out:" .. o.id, height = 36, gap = 10, align = "center", padding = { 0, 12 }, cursor = "pointer",
        radius = style.round(18), background = o.default and style.secondary_container or style.clear,
        hovered = { background = style.hover(o.default and style.secondary_container or style.container,
                                             style.on_surface) },
        pressed = style.squeeze(18, 0.98),
        animate = { background = style.soft, scale = style.quick },
        on_click = function() audio.set_default("output", o.id) end,
        Icon { device_icons[o.kind] or "speaker", size = 18, fill = o.default and 1 or 0,
               color = o.default and style.on_secondary_container or style.on_variant },
        ui.text(o.name, { size = 13, weight = o.default and "semibold" or "medium", marquee = true,
                          max_width = width - 110,
                          color = o.default and style.on_secondary_container or style.on_surface }),
        Spacer {},
        o.default and Icon { "check", size = 18, color = style.on_secondary_container } or false,
      }
    end
    rows[#rows + 1] = Column(list)
  end
  if #rows == 0 then return nil end
  return Column(rows)
end

local animate = { radius = style.slide }
for k, v in pairs(transient.animate) do animate[k] = v end

return Layer {
  layer = "overlay",
  anchor = "bottom",
  output = "focused",
  margin = { 0, 0, 26, 0 },
  -- Room for the shadow, and for opening upward.
  width = width + 60, height = height + 300,
  input = "shape", -- Only the pill takes the pointer.
  namespace = "callia-osd",
  visible = function() return shown.value end,

  Column {
    self = "stretch", justify = "end", align = "center", padding = { 0, 0, 30, 0 },
    function()
      local open = held.value and kind.value == "volume"
      return Column {
        id = "pill",
        width = width, padding = open and { 14, 16, 0, 12 } or { 0, 16, 0, 12 }, align = "stretch",
        radius = style.round(open and 28 or height / 2),
        background = style.fill("osd", style.container),
        shadow = style.shadow_high,
        on_hover = hover, on_click = function() end,
        enter = transient.enter, exit = transient.exit,
        animate = animate,
        more(),
        Row { height = height, align = "center",
              kind.value == "microphone" and mic_row() or level_row() },
      }
    end,
  },
}
