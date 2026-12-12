-- The shared look: every component starts with `style` already made, from
-- the wallpaper's Material scheme and picker.conf's [style]:
--
--   mode       dark (default), light, or auto: light from `light` (07:00)
--              to `dark` (19:00); GTK, Qt and Firefox follow it
--   glass      true: frosted glass where only the wallpaper is behind (the bar)
--   tint       0.32: the glass's tint, 0 clear to 1 solid
--   opacity    0.97: solid surfaces: panels, cards, the launcher, the OSD
--   roundness  1: corner rounding, 0 square to 2 twice as round
--   danger     buttons that destroy something: the scheme's error by default
--
-- Saving picker.conf, or a new wallpaper, redraws every component with it.
-- The colours are Material 3's roles (theme.primary_container and the rest):
-- text on a surface is always the on_ colour of that surface.

local fg, bg = theme.on_surface, theme.surface
local function tone(level) return callia.mix(bg, fg, level) end
local roundness = theme.roundness

style = {
  font = theme.sans,  -- The interface's, picker.conf's [font] sans.
  mono = theme.font,  -- Its [font] mono.
  icons = theme.icon_font,
  mode = theme.mode,  -- "dark" or "light".
  dark = theme.dark,

  -- The surfaces, a step up the ladder for what sits on what.
  tone = tone,                                          -- The surface toward its text, 0 to 1.
  surface = callia.alpha(theme.surface_container, theme.opacity), -- Panels, cards, the launcher.
  window = theme.surface,                               -- An app window's background: always solid.
  container = theme.surface_container_high,             -- A chip or a row on a surface.
  container_high = theme.surface_container_highest,     -- A button on a container.
  container_low = theme.surface_container_low,
  container_lowest = theme.surface_container_lowest,
  on_surface = fg,
  on_variant = theme.on_surface_variant,                -- Secondary text and off states.
  outline = theme.outline_variant,                      -- A surface's edge, where one is needed at all.
  strong_outline = theme.outline,

  -- The accents, each a container and the colour that goes on it.
  primary = theme.primary, on_primary = theme.on_primary,
  primary_container = theme.primary_container, on_primary_container = theme.on_primary_container,
  secondary = theme.secondary, on_secondary = theme.on_secondary,
  secondary_container = theme.secondary_container, on_secondary_container = theme.on_secondary_container,
  tertiary = theme.tertiary, on_tertiary = theme.on_tertiary,
  tertiary_container = theme.tertiary_container, on_tertiary_container = theme.on_tertiary_container,
  danger = theme.danger, on_danger = theme.on_error,     -- Only for destroying something, or real failure.
  danger_container = theme.error_container, on_danger_container = theme.on_error_container,
  inverse = theme.inverse_surface, on_inverse = theme.inverse_on_surface, inverse_primary = theme.inverse_primary,

  clear = callia.alpha(fg, 0),           -- Transparent, for animating to and from.
  scrim = callia.alpha(theme.scrim, 0.4), -- Over what's behind a modal.

  -- Glass: the bar's surface when it's on.
  glass = theme.glass,
  -- The compositor blurs behind callia's surfaces (livia's [effects] blur =
  -- callia): glass shows what's really behind, windows too, not the
  -- wallpaper blurred ahead of time.
  compositor_blur = theme.compositor_blur,
  glass_tint = callia.alpha(theme.surface_container_low, theme.tint),

  -- Shadows: under a surface on the screen, and under one that floats high.
  shadow = { y = 2, blur = 10, color = callia.alpha(theme.shadow, 0x50 / 255) },
  shadow_high = { y = 10, blur = 36, color = callia.alpha(theme.shadow, 0x66 / 255) },

  -- Motion.
  reduced_motion = theme.reduced_motion,
}

-- Material's state layers: the content colour over a container, 8% hovered
-- and 12% pressed.
-- Material 3 Expressive's motion: springs for movement (spatial, with a
-- little bounce) and for colour and opacity (effects, none), each fast,
-- default and slow. Its damping ratios, as callia's damping: 2 ζ √stiffness.
-- With [style] reduced_motion, movement takes the effects' springs too.
-- picker.conf's [animation], beyond speed and enabled (which callia applies
-- itself): springs (expressive, bouncy; standard, calmer) and each kind of
-- motion on or off: opening (panels growing out of what opened them),
-- travel (selections sliding), morph (shapes), waves (wavy lines and the
-- dancing bars), rolling (numbers). Components read style.animation.
local ok_conf, conf = pcall(require, "conf")
local function animation_key(key, default)
  if not ok_conf or not conf.path then return default end
  return conf.get("animation", key, default)
end
style.animation = {
  springs = animation_key("springs", "expressive"),
  opening = animation_key("opening", true) and not theme.reduced_motion,
  travel = animation_key("travel", true),
  morph = animation_key("morph", true) and not theme.reduced_motion,
  waves = animation_key("waves", true),
  rolling = animation_key("rolling", true),
}

local function material(stiffness, ratio, delay)
  return spring { stiffness = stiffness, damping = 2 * ratio * math.sqrt(stiffness), delay = delay }
end
style.motion = {
  fast_effects = material(3800, 1), default_effects = material(1600, 1), slow_effects = material(800, 1),
}
if theme.reduced_motion then
  style.motion.fast_spatial = material(1400, 1)
  style.motion.default_spatial = material(700, 1)
  style.motion.slow_spatial = material(300, 1)
elseif style.animation.springs == "standard" then
  -- Material 3's standard motion: the same pace, barely any bounce.
  style.motion.fast_spatial = material(1000, 0.9)
  style.motion.default_spatial = material(500, 0.95)
  style.motion.slow_spatial = material(250, 0.95)
else
  style.motion.fast_spatial = material(800, 0.6)
  style.motion.default_spatial = material(380, 0.8)
  style.motion.slow_spatial = material(200, 0.8)
end
-- A large surface changing places with its neighbours (the picker's cards):
-- slower, and with no bounce, which on something that large reads as a jolt.
style.glide = theme.reduced_motion and style.motion.default_spatial or material(170, 1)
-- The names the components use.
style.quick = style.motion.fast_spatial    -- Presses, small moves.
style.slide = style.motion.default_spatial -- Surfaces coming and going.
style.soft = style.motion.default_effects  -- Colours.
style.morph = style.animation.morph and style.motion.default_spatial or false -- Shapes: they jump when it's off.
style.fade = ease { duration = 0.2, curve = "out" } -- Opacity: things appearing and going.
-- How far a Scroll's edges fade where there's more past them: content
-- thins out under the edge rather than being cut by it.
style.edge_fade = 28
style.fade_late = ease { duration = 0.22, curve = "in" } -- Opacity that holds, then goes: a panel shrinking away.
style.spin = ease { duration = 1, curve = "linear" } -- A spinner's turn, at a steady pace.
-- A card turning over (tilt 0 to 90, then the other face -90 to 0): half
-- the turn each, the face going first (going true), the one coming after
-- it; and the swap of their opacities at the middle. With reduced motion
-- the faces cross-fade, unturned.
style.turn_half = 0.17
function style.turn(going)
  if theme.reduced_motion then return false end
  return ease { duration = style.turn_half, curve = going and "in" or "out", delay = going and 0 or style.turn_half }
end
style.turn_swap = theme.reduced_motion and style.fade or ease { duration = 0.01, delay = style.turn_half }

-- A list's or grid's items coming in one after another: give the i-th
-- enter = style.stagger_from and animate = style.stagger(i), or
-- style.stagger(i, t) to add to an animate table t. From the ninth on
-- they come together. With reduced motion they only fade.
style.stagger_from = theme.reduced_motion and { opacity = 0 } or { opacity = 0, translate_y = 14 }
function style.stagger(i, t)
  local delay = math.min(i - 1, 8) * 0.025
  t = t or {}
  t.opacity = ease { duration = 0.2, curve = "out", delay = delay }
  if not theme.reduced_motion then t.translate_y = material(380, 0.8, delay) end
  return t
end

-- A hue for telling things apart (folders, kinds of file, tags): the
-- scheme's primary, secondary and tertiary, or blue, amber, rose, violet,
-- green and teal, each made from its seed by the same Material scheme as
-- the wallpaper's, so it holds its contrast in light and dark. Returns
-- { container, on_container, accent }; unknown names are primary.
local hue_seeds = { blue = "#4a8cff", amber = "#e5a034", rose = "#e85d87", violet = "#9370ff",
                    green = "#4caf6a", teal = "#26a69a" }
local hues = {}
function style.hue(name)
  local made = hues[name]
  if made then return made end
  local seed = hue_seeds[name]
  if seed then
    local s = callia.scheme(seed, theme.dark, "tonal_spot")
    made = { container = s.primary_container, on_container = s.on_primary_container, accent = s.primary }
  else
    local role = (name == "secondary" or name == "tertiary") and name or "primary"
    made = { container = theme[role .. "_container"], on_container = theme["on_" .. role .. "_container"],
             accent = theme[role] }
  end
  hues[name] = made
  return made
end

function style.hover(container, content) return callia.mix(container, content, 0.08) end
function style.press(container, content) return callia.mix(container, content, 0.12) end

-- A corner radius, scaled by [style] roundness. Pills stay pills at 1.
function style.round(radius) return radius * roundness end

-- Material 3 Expressive's press: the corners tighten to about half and the
-- control gives a little (give, 0.96 by default). For pressed = ...; the
-- widget animates radius and scale. radius is its resting one, before
-- style.round.
function style.squeeze(radius, give)
  return { radius = style.round(radius * 0.55), scale = give or 0.95 }
end

-- A button's colours by kind: "filled" (primary), "tonal" (the secondary
-- container), "danger" (error, for what destroys something) or "text" (no
-- fill). { background, hovered, text }.
function style.button(kind)
  if kind == "filled" then
    return { background = style.primary, hovered = style.hover(style.primary, style.on_primary), text = style.on_primary }
  elseif kind == "danger" then
    return { background = style.danger, hovered = style.hover(style.danger, style.on_danger), text = style.on_danger }
  elseif kind == "text" then
    return { background = style.clear, hovered = callia.alpha(style.primary, 0.08), text = style.primary }
  end
  return {
    background = style.secondary_container,
    hovered = style.hover(style.secondary_container, style.on_secondary_container),
    text = style.on_secondary_container,
  }
end

-- Frosted glass for a surface that only the wallpaper is behind, such as the
-- bar: the wallpaper blurred, lined up with it and following its transition,
-- under the tint and the edge. Put style.frost(radius) first in the
-- surface's Box; it's nothing while [style] glass is off.
local frost_from, frost_done
function style.frost(radius)
  if not style.glass then return nil end
  if style.compositor_blur then
    -- The tint alone, firm enough that livia counts it as the surface.
    return Box { self = "stretch", radius = style.round(radius),
                 background = callia.alpha(theme.surface_container_low, math.max(theme.tint, 0.62)) }
  end
  if not frost_from then
    frost_from = state(nil)
    callia.on_change(function() return wallpaper.soft or "" end, function(_, before)
      frost_from.value = before ~= "" and before or nil
      if frost_done then frost_done:stop() end
      frost_done = callia.after(2.7, function() frost_from.value = nil end)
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
        previous = from, map = from and wallpaper.map or nil,
        enter = from and { progress = 0 } or { opacity = 0 },
        animate = from and { progress = ease { duration = 2.6, curve = "in-out" } } or { opacity = style.soft },
      }
    end,
    Box {
      self = "stretch", radius = radius, background = style.glass_tint,
    },
  }
end

-- A concave corner, r square, in colour: where a latched bar's inner edge
-- meets the screen's side (or at the screen's corners), so the bar seems to
-- grow out of the edge. edge is the bar's ("top", "bottom", "left",
-- "right"), at "start" (left or top) or "end". The fill is a ring's inside:
-- a ring from r to 2r round the far corner, clipped to the square.
function style.fillet(edge, at, r, color, extra)
  local side = edge == "left" or edge == "right"
  local far_x, far_y -- The ring's centre, the corner away from the screen's.
  if side then
    far_x = edge == "left" and r or 0
    far_y = at == "start" and r or 0
  else
    far_x = at == "start" and r or 0
    far_y = edge == "top" and r or 0
  end
  local t = {
    width = r, height = r, clip = true, justify = "start", align = "start",
    Box { width = 4 * r, height = 4 * r, radius = 2 * r, border = r, border_color = color,
          translate_x = far_x - 2 * r, translate_y = far_y - 2 * r },
  }
  for k, v in pairs(extra or {}) do t[k] = v end
  return Box(t)
end

-- Material 3's type scale, each a size and a weight; the "emphasized" ones
-- are Expressive's heavier versions. digits and digits_bold are for the
-- big numbers (a clock, a percentage): narrow and round, which a variable
-- font such as Google Sans Flex has; others take only the weight.
style.type = {
  display_large = { size = 57, weight = 400 }, display_medium = { size = 45, weight = 400 },
  display_small = { size = 36, weight = 400 },
  headline_large = { size = 32, weight = 400 }, headline_medium = { size = 28, weight = 400 },
  headline_small = { size = 24, weight = 400 },
  title_large = { size = 22, weight = 400 }, title_medium = { size = 16, weight = 500 },
  title_small = { size = 14, weight = 500 },
  body_large = { size = 16, weight = 400 }, body_medium = { size = 14, weight = 400 },
  body_small = { size = 12, weight = 400 },
  label_large = { size = 14, weight = 500 }, label_medium = { size = 12, weight = 500 },
  label_small = { size = 11, weight = 500 },
  digits = { size = 57, weight = 500, stretch = 70, round = 100 },
  digits_bold = { size = 57, weight = 800, stretch = 45, round = 100 },
}
for _, name in ipairs { "display", "headline", "title", "body", "label" } do
  for _, size in ipairs { "large", "medium", "small" } do
    local base = style.type[name .. "_" .. size]
    style.type[name .. "_" .. size .. "_emphasized"] = { size = base.size, weight = base.weight + 200 }
  end
end

-- A Text in one of the type scale's styles: style.text("title_medium",
-- { "Wi-Fi", color = style.on_surface }). What t sets wins.
function style.text(kind, t)
  local preset = style.type[kind]
  if not preset then error("style.text: no type style " .. tostring(kind), 2) end
  if type(t) ~= "table" then t = { t } end
  for key, value in pairs(preset) do
    if t[key] == nil then t[key] = value end
  end
  if t.font == nil then t.font = style.font end
  return Text(t)
end

-- Glass, surface by surface: [style] glass turns it on for them all, and
-- glass_bar, glass_dock, glass_panels, glass_notifications,
-- glass_launcher and glass_osd (true by default) each one's own.
local conf_ok, conf = pcall(require, "conf")
function style.glass_on(name)
  if not style.glass then return false end
  if not (conf_ok and conf.get) then return true end
  return conf.get("style", "glass_" .. name, true)
end

-- A floating surface's fill: see-through over what the compositor blurs
-- behind it, when glass is on for that kind of surface; else base as it is.
-- Surfaces only the wallpaper is behind (the bar, the dock) use frost.
function style.fill(name, base)
  if style.compositor_blur and style.glass_on(name) then
    return callia.alpha(base, math.min(0.74, theme.opacity))
  end
  return base
end

-- A panel's surface: solid, or glass when the compositor blurs behind it.
style.panel = style.fill("panels", style.surface)
