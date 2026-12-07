-- The OSD: a pill near the bottom of the focused screen when the volume,
-- the microphone or the brightness changes, from the keys, the bar, the
-- mixer or anything else. It slips away after a moment.

local font = style.font
local seconds = 1.5 -- How long it stays after the last change.

local tone = style.tone
local surface = style.surface
local on_surface = style.on_surface
local on_variant = style.on_variant
local primary = style.primary
local on_primary = style.on_primary
local track = callia.alpha(theme.foreground, 0.12)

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

local height = 52
local bar_width = 172 -- The track.
local text_width = 44 -- Room for "100%" and "Muted", right-aligned.
local width = 8 + 36 + 12 + bar_width + 12 + text_width + 16

return Layer {
  layer = "overlay",
  anchor = "bottom",
  output = "focused",
  margin = { 0, 0, 56, 0 },
  width = width + 40, height = height + 40,  -- Room for the shadow.
  input = false,
  namespace = "callia-osd",
  visible = function() return shown.value end,
  align = "center",

  Row {
    id = "pill",
    width = width, height = height,
    padding = { 0, 16, 0, 8 }, gap = 12,
    radius = style.round(height / 2),
    background = surface,
    border = 1, border_color = style.outline,
    shadow = style.shadow_high,
    enter = { opacity = 0, translate_y = 20, scale = 0.94 },
    exit = { opacity = 0, translate_y = 14, scale = 0.96 },
    animate = {
      opacity = ease { duration = 0.16 },
      translate_y = spring { stiffness = 320, damping = 26 },
      scale = spring { stiffness = 320, damping = 26 },
    },

    -- The icon, in a circle of the primary color (dimmed when off).
    Box {
      id = "badge",
      width = 36, height = 36, radius = style.round(18),
      background = function() return muted.value and track or primary end,
      animate = { background = ease { duration = 0.18 } },
      Icon {
        function() return icon() end, size = 18,
        color = function() return muted.value and on_variant or on_primary end,
      },
    },

    function()
      if kind.value == "microphone" then
        return Text {
          muted.value and "Microphone off" or "Microphone on",
          font = font .. ":semibold", size = 14, color = on_surface, grow = 1,
        }
      end
      return Row {
        grow = 1, gap = 12,
        -- The level: a track with a fill that springs to the new value.
        Box {
          id = "track",
          width = bar_width, height = 6, radius = style.round(3), background = track,
          align = "start",
          Box {
            id = "fill",
            width = math.max(6, bar_width * math.min(level.value, 100) / 100), height = 6, radius = style.round(3),
            background = muted.value and on_variant or primary,
            animate = { width = spring { stiffness = 420, damping = 34 }, background = ease { duration = 0.18 } },
          },
        },
        -- Right-aligned in a fixed slot, so the edge stays tidy and the
        -- pill doesn't shift as the number changes width.
        Row {
          width = text_width, justify = "end",
          Text {
            muted.value and "Muted" or (level.value .. "%"),
            font = font .. ":semibold", size = 14,
            color = muted.value and on_variant or on_surface,
          },
        },
      }
    end,
  },
}
