-- The shared look: every component starts with `style` already made, from
-- the wallpaper's palette and caliv.conf's [style]:
--
--   glass      true: frosted glass where only the wallpaper is behind (the bar)
--   tint       0.32: the glass's tint, 0 clear to 1 solid
--   opacity    0.97: solid surfaces: panels, cards, the launcher, the OSD
--   roundness  1: corner rounding, 0 square to 2 twice as round
--   danger     #d93a3f: buttons that destroy something
--
-- Saving caliv.conf, or a new wallpaper, redraws every component with it.

local fg, bg = theme.foreground, theme.background
local function tone(level) return caliv.mix(bg, fg, level) end
local roundness = theme.roundness

style = {
  font = theme.sans,  -- The interface's, caliv.conf's [font] sans.
  mono = theme.font,  -- Its [font] mono.
  icons = theme.icon_font,

  -- Colours, in Material 3's roles.
  tone = tone,                          -- The background toward the foreground, 0 to 1.
  surface = caliv.alpha(tone(0.05), theme.opacity),
  window = tone(0.05),                  -- An app window's background: always solid.
  container = tone(0.10),               -- A chip or a row on a surface.
  container_high = tone(0.14),          -- A button on a container.
  on_surface = fg,
  on_variant = caliv.alpha(fg, 0.62),   -- Secondary text and off states.
  outline = caliv.alpha(fg, 0.08),      -- A surface's edge.
  primary = theme.accent,
  on_primary = bg,
  danger = theme.danger,
  on_danger = "#ffffff",
  clear = caliv.alpha(fg, 0),           -- Transparent, for animating to and from.
  scrim = "#00000066",                  -- Over what's behind a modal.

  -- Glass: the bar's surface when it's on.
  glass = theme.glass,
  glass_tint = caliv.alpha(tone(0.04), theme.tint),

  -- Shadows: under a surface on the screen, and under one that floats high.
  shadow = { y = 2, blur = 10, color = "#00000050" },
  shadow_high = { y = 10, blur = 36, color = "#00000066" },

  -- Motion.
  quick = spring { stiffness = 420, damping = 34 }, -- Presses, small moves.
  slide = spring { stiffness = 260, damping = 26 }, -- Surfaces coming and going.
  soft = ease { duration = 0.16 },                  -- Colours.
}

-- A corner radius, scaled by [style] roundness. Pills stay pills at 1.
function style.round(radius) return radius * roundness end

-- A button's colours by kind: "filled" (the accent), "tonal" (a container),
-- "danger" (red, for what destroys something) or "text" (no fill).
-- { background, hovered, text }.
function style.button(kind)
  if kind == "filled" then
    return { background = style.primary, hovered = caliv.mix(style.primary, bg, 0.12), text = style.on_primary }
  elseif kind == "danger" then
    return { background = style.danger, hovered = caliv.mix(style.danger, "#000000", 0.12), text = style.on_danger }
  elseif kind == "text" then
    return { background = style.clear, hovered = caliv.alpha(fg, 0.08), text = style.primary }
  end
  return { background = style.container_high, hovered = caliv.mix(style.container_high, fg, 0.08), text = fg }
end

-- Frosted glass for a surface that only the wallpaper is behind, such as the
-- bar: the wallpaper blurred, lined up with it and following its transition,
-- under the tint and the edge. Put style.frost(radius) first in the
-- surface's Box; it's nothing while [style] glass is off.
local frost_from, frost_done
function style.frost(radius)
  if not style.glass then return nil end
  if not frost_from then
    frost_from = state(nil)
    caliv.on_change(function() return wallpaper.soft or "" end, function(_, before)
      frost_from.value = before ~= "" and before or nil
      if frost_done then frost_done:stop() end
      frost_done = caliv.after(2.7, function() frost_from.value = nil end)
    end)
  end
  radius = style.round(radius)
  return Box {
    self = "stretch",
    function()
      local image = wallpaper.soft
      if not image then return nil end
      local from = frost_from.value
      return Image {
        image, id = image, fit = "screen", self = "stretch", radius = radius,
        width = 0, height = 0, -- Stretched to the surface; its own size would set the surface's.
        previous = from, map = from and wallpaper.map or nil,
        enter = from and { progress = 0 } or { opacity = 0 },
        animate = from and { progress = ease { duration = 2.6, curve = "in-out" } } or { opacity = style.soft },
      }
    end,
    Box {
      self = "stretch", radius = radius, background = style.glass_tint,
      border = 1, border_color = style.outline,
    },
  }
end
