-- Shared widgets in the shared look: local ui = require "ui".
--
--   ui.text(text, { size, color, weight, ... })     a label in style.font
--   ui.button { "Save", kind, size, icon, on_click, id, disabled }   kind: filled, tonal (default), outlined, text, danger
--   ui.icon_button { icon, kind, selected, on_click, id, size, width }
--   ui.fab { icon, label, extended, on_click, id, size }   unfolds its label on hover
--   ui.chip { "Label", kind, selected, icon, count, on_click, on_remove, id }   kind: filter, assist, input
--   ui.switch { on, on_change, icon, id, disabled }  on_change(new_value)
--   ui.checkbox { checked, on_change, id }
--   ui.radio { selected, on_change, id }
--   ui.slider { value, on_change, width, step, size, icon, from, to, bubble, id }   value 0 to 1; size "large" with icon
--   ui.progress { value, ring, wavy, playing, speed, width, size, id }
--   ui.segmented { options, value, on_change, small, id }   a connected button group; options: { { value, "Label", icon }, ... }
--   ui.field { value, label, placeholder, kind, icon, trailing, supporting, error, secret, on_submit, on_change, width, focus, id }
--   ui.search { value, placeholder, on_change, on_submit, leading, trailing, width, id }   a pill to search in
--   ui.tooltip { "Text", widget, place, delay, id }   the text over the widget once the pointer rests on it
--   ui.tip(text, { key, place, delay })             a tooltip's parts for a widget of your own: on_hover, popup, hide
--   ui.menu { open = state, place, width, max_height, { "Item", icon, on_click, trailing, danger, selected, disabled }, "-", ... }
--   ui.scrim { on_click }                            the screen dimmed behind a modal panel
--   ui.date_picker { value = { year, month, day }, on_change, first_weekday, id }
--   ui.time_picker { value = { hour, minute }, on_change, twelve, step, id }
--   ui.row { title, subtitle, leading, trailing, selected, on_click, id }
--   ui.section { "Title", ...rows }                  a heading over a grouped list, each row a segment
--   ui.section { "Title", ...rows, collapsible = true, id, open, summary }   one whose heading folds it
--   ui.fold(id, open)                               opens or folds that collapsible section
--   ui.reveal(key)                                  .on_hover on a row, .wrap(action) shown while it's hovered
--   ui.shake(props, on)                             props entering with a shake: a refusal
--   ui.swipe(key, width, on_dismiss, toward)        a card dragged to the edge goes: on_drag, translate_x, opacity
--   ui.ornament { w, h, shape, color, corner, turn }  a large faint shape behind a hero tile, on its corner
--   ui.title_bar { title, icon, height, ...widgets }  an app's own title bar, for a Window with decorations = false
--   ui.frame { ...widgets }                          that Window's content: its background, rounded corners and edge
--   ui.nav { icon, "Label", selected, badge, on_click, group, id }   a sidebar's entry; one indicator travels per group
--   ui.indicator(name, radius, color)                a selection indicator that travels between a group's items
--   ui.card { kind, on_click, padding, gap, ...children }    kind: filled, elevated, outlined
--   ui.stat { value, unit, label, icon, progress, kind }     a big number in a tile
--   ui.empty { icon, title, text, action, compact } what shows where there's nothing
--   ui.pane { title, subtitle, icon, shape, trailing, width, trailing_width, ...children }   a page's main control on a slab, its header saying the value
--   ui.columns(n, width, min, gap)                   columns for n cells of at least min, balanced over the rows
--   ui.cells(n, width, min, max, gap)                those columns and each cell's width, no wider than max
--   ui.feature { title, summary, icon, shape, on, on_change, width, footer }   a feature as a tile: on fills it and morphs its icon
--   ui.rail { items = { { value, icon, "Label", badge } }, value, on_change, top }
--   ui.nav_bar { items, value, on_change }           the rail as a row, at a narrow window's foot
--   ui.roll { "12:45", id, font, size, weight, stretch, round, color, direction }   numbers that roll
--   ui.fade_text(text, { id, raw, ...ui.text's options })   text that cross-fades when it changes
--   ui.stepper { value, min, max, step, on_change, format, small, id }   − 26 + as connected buttons
--   ui.split_button { "Label", icon, on_click, open, items, kind, id }   a main action and a menu of the others
--   ui.toolbar { ...buttons }                        a pill of buttons for a header
--   ui.pair(row, row)                               two short rows side by side in a ui.section
--   ui.motion(kind, options, card)                 how a surface opens and closes: panel, modal, transient
--   ui.only(name)                                    as a surface opens: the others close
--   ui.from(id), ui.origin(...), ui.grow_from(origin, at, leaving)   a panel growing out of what opened it
--   ui.sheet { title, side, width, on_close, ...children }   a side panel over a scrim
--   ui.keys { ["ctrl+q"] = quit, Escape = close }   shortcuts, as an on_key
--   ui.surface(kind, function() ... end)            build what's on a surface of this kind
--   ui.colors(kind)                                  { background, content, variant, outline, hover, press, nested }
--   ui.icon(name, { size, color, fill, ... })        a Material Symbol in the surface's content colour
--
-- The surface context: what a widget is on decides its colours, so text on a
-- primary container is on_primary_container, never on_surface. Lua builds a
-- widget's children before the widget, so the context is a function's:
--
--   ui.surface("primary_container", function()
--     return Box { background = ui.colors().background, ui.text("Hi") }
--   end)
--
-- Kinds: surface (the default), container_lowest, container_low, container,
-- container_high, primary, primary_container, secondary, secondary_container,
-- tertiary, tertiary_container, danger, danger_container, inverse.
--
-- Everything follows `style`, so picker.conf's [style] changes it too. Put a
-- file of the same name in ~/.config/callia/lib/ to change them all.

local ui = {}

-- Each kind of surface: its background, what's written on it, quieter
-- writing, and the surface a card on it takes.
local surfaces = {
  surface = { "surface", "on_surface", "on_variant", "container_high" },
  container_lowest = { "container_lowest", "on_surface", "on_variant", "container_low" },
  container_low = { "container_low", "on_surface", "on_variant", "container" },
  container = { "container", "on_surface", "on_variant", "container_high" },
  container_high = { "container_high", "on_surface", "on_variant", "surface" },
  primary = { "primary", "on_primary", "on_primary", "primary_container" },
  primary_container = { "primary_container", "on_primary_container", "on_primary_container", "primary" },
  secondary = { "secondary", "on_secondary", "on_secondary", "secondary_container" },
  secondary_container = { "secondary_container", "on_secondary_container", "on_secondary_container", "secondary" },
  tertiary = { "tertiary", "on_tertiary", "on_tertiary", "tertiary_container" },
  tertiary_container = { "tertiary_container", "on_tertiary_container", "on_tertiary_container", "tertiary" },
  danger = { "danger", "on_danger", "on_danger", "danger_container" },
  danger_container = { "danger_container", "on_danger_container", "on_danger_container", "danger" },
  inverse = { "inverse", "on_inverse", "on_inverse", "inverse_primary" },
}
local stack = { "surface" }

-- What the widgets remember between builds, made when ui is required (a
-- binding can't make a state): the tooltip showing (one at a time), the
-- FAB under the pointer, the month each date picker shows.
local tip_shown = state(nil)
local fab_over = state(nil)
local picker_months = state({})
local revealed = state(nil) -- ui.reveal: the key the pointer is over.
local folded = state({})
local swiping = state(nil) -- ui.swipe: { key, dx } while a card is dragged sideways. -- ui.section { collapsible }: the ids folded or opened by hand.

-- The colours for a kind of surface, or the one being built on.
function ui.colors(kind)
  kind = kind or stack[#stack]
  local s = surfaces[kind]
  if not s then error("ui: no surface called " .. tostring(kind), 2) end
  local background, content = style[s[1]], style[s[2]]
  local variant = style[s[3]]
  if s[3] == s[2] then variant = callia.alpha(content, 0.78) end
  return {
    kind = kind, background = background, content = content, variant = variant,
    outline = callia.alpha(content, 0.16),
    hover = style.hover(background, content), press = style.press(background, content),
    nested = s[4],
  }
end

-- The kind of surface being built on.
function ui.on() return stack[#stack] end

-- Build what's on a surface of this kind: the widgets made inside build()
-- take their colours from it. Returns what build returns.
function ui.surface(kind, build)
  if not surfaces[kind] then error("ui.surface: no surface called " .. tostring(kind), 2) end
  stack[#stack + 1] = kind
  local ok, result = pcall(build)
  stack[#stack] = nil
  if not ok then error(result, 0) end
  return result
end

-- The last integer key: where a list with nils in it ends.
local function maxn(t)
  local n = #t
  for k in pairs(t) do
    if math.type(k) == "integer" and k > n then n = k end
  end
  return n
end

local function merge(t, extra)
  for k, v in pairs(extra or {}) do t[k] = v end
  return t
end

-- A group's selection indicator: built in the chosen item, it travels from
-- the one chosen before (travel, in C), stretching on the way. Put it first
-- in a Box, so what's in the item draws over it, and give what comes after
-- it ids: it comes and goes before them.
local function indicator(name, radius, color)
  -- [animation] travel = false: it's simply where the choice is.
  return Box { travel = style.animation.travel and name or nil, self = "stretch", radius = radius, background = color }
end
ui.indicator = indicator

function ui.text(text, options)
  options = options or {}
  local weight = options.weight
  local t = {
    text, font = style.font .. (weight and (":" .. weight) or ""),
    size = options.size or 14, color = options.color or ui.colors().content,
  }
  options.weight, options.size, options.color = nil, nil, nil
  return Text(merge(t, options))
end

function ui.icon(name, options)
  local t = merge({ name, size = 18, color = ui.colors().content }, options)
  return Icon(t)
end

-- Colours for a control on the surface being built on: on the neutral
-- surfaces Material's own roles; on a coloured one (primary, tertiary
-- container, ...), the surface's content colour and tints of it, so they
-- never vanish into it.
local neutral = { surface = true, container_lowest = true, container_low = true, container = true,
                  container_high = true }
local function control_colors(kind)
  local c = ui.colors()
  if neutral[c.kind] then
    if kind == "outlined" then
      return { background = style.clear, hovered = callia.alpha(style.on_variant, 0.08), text = style.on_variant,
               border = style.strong_outline }
    end
    local b = style.button(kind)
    return { background = b.background, hovered = b.hovered, text = b.text }
  end
  if kind == "filled" or kind == "danger" then
    return { background = c.content, hovered = style.hover(c.content, c.background), text = c.background }
  elseif kind == "text" or kind == "outlined" then
    return { background = style.clear, hovered = callia.alpha(c.content, 0.08), text = c.content,
             border = kind == "outlined" and callia.alpha(c.content, 0.5) or nil }
  end
  local tint = callia.alpha(c.content, 0.14)
  return { background = tint, hovered = callia.alpha(c.content, 0.22), text = c.content }
end
ui.control_colors = control_colors

local heights = { small = 32, medium = 40, large = 56 }

-- Material 3 Expressive's button: a pill whose corners tighten as it's
-- pressed. kind: filled, tonal (default), outlined, text, danger; size:
-- small (32), medium (40), large (56), or height.
function ui.button(t)
  local kind = control_colors(t.kind or "tonal")
  local height = t.height or heights[t.size] or 36
  local large = height >= 48
  return Row {
    id = t.id, height = height, padding = { 0, t.icon and (large and 24 or 14) or (large and 28 or 18), 0,
                                            t.icon and (large and 20 or 12) or (large and 28 or 18) },
    gap = large and 10 or 6,
    radius = style.round(height / 2), justify = "center", align = "center", grow = t.grow, self = t.self,
    background = kind.background, cursor = t.disabled and "not-allowed" or "pointer",
    opacity = t.disabled and 0.38 or 1,
    border = kind.border and 1 or 0, border_color = kind.border,
    hovered = not t.disabled and { background = kind.hovered } or nil,
    pressed = not t.disabled and style.squeeze(height / 2, 0.97) or nil,
    animate = { background = style.soft, scale = style.quick, radius = style.quick, opacity = style.soft },
    on_click = not t.disabled and t.on_click or nil,
    t.icon and Icon { t.icon, size = large and 22 or 16, weight = 600, fill = t.fill or 0, color = kind.text } or nil,
    ui.text(t[1], { size = large and 16 or 13, color = kind.text, weight = "semibold" }),
  }
end

-- An icon button. kind: standard (default, no container), filled, tonal,
-- outlined. selected makes it a toggle: filled when on, and round when off,
-- a rounded square when on. width makes it wider than tall, a rounded
-- square, for a row of them filling the width.
function ui.icon_button(t)
  local size = t.size or 36
  local on = t.selected
  local kind = t.kind or (on ~= nil and "tonal" or "standard")
  local c = ui.colors()
  local background, content, border
  if on then
    background, content = control_colors("filled").background, control_colors("filled").text
  elseif kind == "filled" then
    local k = control_colors("filled") background, content = k.background, k.text
  elseif kind == "tonal" then
    local k = control_colors("tonal") background, content = k.background, k.text
  elseif kind == "danger" then
    background, content = style.danger, style.on_danger
  else
    background, content = style.clear, neutral[c.kind] and style.on_variant or c.content
    border = kind == "outlined" and (neutral[c.kind] and style.outline or callia.alpha(c.content, 0.4)) or nil
  end
  local wide = t.width and t.width > size
  return Box {
    id = t.id, width = t.width or size, height = size, grow = t.grow, cursor = "pointer",
    radius = style.round(wide and size * 0.3 or size / 2),
    -- Round when off, a rounded square when on: Material 3 Expressive's toggle.
    shape = (on ~= nil and not wide) and (on and "square" or "circle") or nil,
    background = background, border = border and 1 or 0, border_color = border,
    hovered = { background = style.hover(background.a and background.a > 0 and background or c.background, content) },
    pressed = style.squeeze(wide and size * 0.3 or size / 2, 0.92),
    animate = { background = style.soft, scale = style.quick, shape = style.morph, radius = style.quick },
    on_click = t.on_click,
    Icon { t[1], size = math.floor(size * 0.5), fill = (on or t.fill) and 1 or 0, animate = { fill = style.soft },
           color = content },
  }
end

-- Material 3's floating action button: a rounded square in the primary
-- container, 56 (or size) on a side; with a label, it unfolds the label on
-- hover, or keeps it out with extended = true.
function ui.fab(t)
  local size = t.size or 56
  local key = t.id or ("fab:" .. tostring(t[1]))
  local open = t.label and (t.extended or fab_over.value == key)
  return Row {
    id = key, height = size, min_width = size, radius = style.round(size * 0.3), cursor = "pointer",
    padding = { 0, open and 20 or 0, 0, open and 16 or 0 }, gap = open and 10 or 0,
    justify = "center", align = "center", clip = true,
    background = style.primary_container, shadow = style.shadow,
    hovered = { background = style.hover(style.primary_container, style.on_primary_container) },
    pressed = style.squeeze(size * 0.3, 0.97),
    animate = { background = style.soft, radius = style.quick, scale = style.quick, width = style.slide },
    on_hover = function(inside)
      if inside then fab_over.value = key elseif fab_over.value == key then fab_over.value = nil end
    end,
    on_click = t.on_click,
    Icon { t[1], size = math.floor(size * 0.43), fill = 1, color = style.on_primary_container },
    open and ui.text(t.label, { size = 15, weight = "semibold", color = style.on_primary_container,
                                enter = { opacity = 0 }, animate = { opacity = style.soft } }) or nil,
  }
end

-- Material 3's chips, as pills. kind: filter (default; selected fills it
-- with the secondary container and a check, off is a dashed outline, as
-- what's off reads at a glance), assist (an outlined action), input (a
-- value with on_remove's ×).
function ui.chip(t)
  local kind = t.kind or "filter"
  local on = t.selected
  local c = ui.colors()
  local filled = (kind == "filter" and on) or (kind == "input" and on)
  local background = filled and (neutral[c.kind] and style.secondary_container or callia.alpha(c.content, 0.16))
                     or style.clear
  local content = filled and (neutral[c.kind] and style.on_secondary_container or c.content)
                  or (neutral[c.kind] and style.on_variant or c.content)
  local outline = neutral[c.kind] and style.strong_outline or callia.alpha(c.content, 0.5)
  local icon = t.icon or (kind == "filter" and on and "check") or nil
  return Row {
    id = t.id, height = t.height or 32, radius = style.round((t.height or 32) / 2), gap = 6, align = "center",
    padding = { 0, kind == "input" and 8 or 14, 0, icon and 10 or 14 }, cursor = "pointer",
    background = background,
    border = filled and 0 or 1, border_color = outline,
    border_dash = (kind == "filter" and not on) and { 4, 3 } or nil,
    hovered = { background = style.hover(filled and background or c.background, content) },
    pressed = style.squeeze((t.height or 32) / 2),
    animate = { background = style.soft, scale = style.quick, radius = style.quick },
    on_click = t.on_click,
    icon and Icon { icon, size = 16, weight = 600, fill = filled and 1 or 0, color = content } or nil,
    ui.text(t[1], { size = 13, weight = "semibold", color = content }),
    t.count and Box { height = 18, min_width = 18, padding = { 0, 6 }, radius = style.round(9), align = "center",
                      justify = "center", background = callia.alpha(content, 0.14),
                      ui.text(tostring(t.count), { size = 11, weight = "bold", color = content }) } or nil,
    kind == "input" and t.on_remove and Box {
      width = 20, height = 20, radius = style.round(10), justify = "center", align = "center", cursor = "pointer",
      hovered = { background = callia.alpha(content, 0.12) },
      on_click = function() t.on_remove() end,
      Icon { "close", size = 14, color = content },
    } or nil,
  }
end

-- Material 3's switch: the track fills with the accent and the thumb grows,
-- with a check in it (or icon) when on.
function ui.switch(t)
  local on = t.on
  return Box {
    id = t.id, width = 52, height = 32, radius = style.round(16),
    cursor = t.disabled and "not-allowed" or "pointer", opacity = t.disabled and 0.38 or 1,
    background = on and style.primary or style.container_high,
    border = on and 0 or 2, border_color = style.strong_outline,
    animate = { background = style.soft, opacity = style.soft },
    on_click = not t.disabled and function() if t.on_change then t.on_change(not on) end end or nil,
    Box {
      width = on and 24 or 16, height = on and 24 or 16, radius = style.round(12),
      background = on and style.on_primary or style.strong_outline,
      translate_x = on and 10 or -10, justify = "center", align = "center",
      pressed = { width = 28, height = 28 },
      animate = { translate_x = style.quick, width = style.quick, height = style.quick, background = style.soft },
      on and Icon { t.icon or "check", size = 14, weight = 600, color = style.primary,
                    enter = { opacity = 0, scale = 0.5 }, animate = { opacity = style.soft, scale = style.quick } } or nil,
    },
  }
end

-- Material 3's checkbox: a rounded square, filled with a check when checked.
function ui.checkbox(t)
  local on = t.checked
  return Box {
    id = t.id, width = 40, height = 40, radius = style.round(20), cursor = "pointer", justify = "center", align = "center",
    hovered = { background = callia.alpha(on and style.primary or style.on_surface, 0.08) },
    on_click = function() if t.on_change then t.on_change(not on) end end,
    Box {
      width = 18, height = 18, radius = style.round(3), justify = "center", align = "center",
      background = on and style.primary or style.clear,
      border = on and 0 or 2, border_color = style.on_variant,
      animate = { background = style.soft },
      on and Icon { "check", size = 15, weight = 700, color = style.on_primary,
                    enter = { opacity = 0, scale = 0.4 }, animate = { opacity = style.soft, scale = style.quick } } or nil,
    },
  }
end

-- Material 3's radio button: a ring, with a dot when selected.
function ui.radio(t)
  local on = t.selected
  return Box {
    id = t.id, width = 40, height = 40, radius = style.round(20), cursor = "pointer", justify = "center", align = "center",
    hovered = { background = callia.alpha(on and style.primary or style.on_surface, 0.08) },
    on_click = function() if t.on_change and not on then t.on_change(true) end end,
    Box {
      width = 20, height = 20, radius = 10, justify = "center", align = "center",
      border = 2, border_color = on and style.primary or style.on_variant,
      animate = { border_color = style.soft },
      Box { width = on and 10 or 0, height = on and 10 or 0, radius = 5, background = style.primary,
            animate = { width = style.quick, height = style.quick } },
    },
  }
end

-- Material 3 Expressive's slider: a thick track, the part up to the value in
-- the primary colour, a thin handle with a gap each side. value 0 to 1,
-- dragged, scrolled, or Left and Right. size: "medium" (a 16 px track, the
-- default) or "large" (40, with icon inside the filled end, as a quick
-- setting's volume). track and handle set the heights for a tighter one.
local dragging = state(nil) -- The slider being dragged, by id: its value bubble shows.

function ui.slider(t)
  -- from and to: an icon at each end (brightness low and high), outside
  -- the track, the whole as wide as width; a click on one steps a tenth
  -- (or calls on_from and on_to: the volume's low end mutes).
  if t.from or t.to then
    local icon_size = t.size == "large" and 22 or 20
    local inner = {}
    for k, v in pairs(t) do inner[k] = v end
    inner.from, inner.to = nil, nil
    inner.width = (t.width or 220) - (t.from and icon_size + 10 or 0) - (t.to and icon_size + 10 or 0)
    local function end_icon(which, icon, delta, handler)
      return Box {
        id = (t.id or "slider") .. ":" .. which, width = icon_size + 8, height = icon_size + 8,
        radius = style.round((icon_size + 8) / 2), justify = "center", align = "center", cursor = "pointer",
        hovered = { background = style.hover(style.clear, style.on_surface) }, pressed = { scale = 0.88 },
        animate = { background = style.soft, scale = style.quick },
        on_click = function()
          if handler then return handler() end
          local v = math.max(0, math.min(1, (t.value or 0) + delta))
          if t.on_change then t.on_change(v) end
        end,
        Icon { icon, size = icon_size, color = style.on_variant },
      }
    end
    return Row {
      gap = 2, align = "center",
      t.from and end_icon("from", t.from, -0.1, t.on_from) or nil,
      ui.slider(inner),
      t.to and end_icon("to", t.to, 0.1, t.on_to) or nil,
    }
  end
  local width = t.width or 220
  local step = t.step or 0.01
  local value = math.max(0, math.min(1, t.value or 0))
  local large = t.size == "large"
  local track = t.track or (large and 40 or 16)
  local handle_h = t.handle or (large and track + 12 or 44)
  local gap, handle_w = 6, 4
  local function set(v)
    v = math.floor(math.max(0, math.min(1, v)) / step + 0.5) * step
    if t.on_change and v ~= value then t.on_change(v) end
  end
  local outer, inner = style.round(track / 2), style.round(math.min(4, track / 4))
  local used = math.max(0, width * value - gap - handle_w / 2)
  local left = math.max(0, width * (1 - value) - gap - handle_w / 2)
  local icon_inside = t.icon and used >= track + 8
  local id = t.id or "slider"
  -- The value bubble: over the handle while it's dragged, in the inverse
  -- colours; bubble(value) says what (a percentage by default), false for none.
  local bubble
  if t.bubble ~= false and dragging.value == id then
    local text = t.bubble and t.bubble(value) or (math.floor(value * 100 + 0.5) .. "%")
    local bw, bh = 52, 30
    bubble = Box {
      id = id .. ":bubble", self = "start", width = bw, height = bh, radius = style.round(bh / 2),
      justify = "center", align = "center", background = style.inverse,
      translate_x = width * value - bw / 2, translate_y = -bh - 4, origin_x = 0.5, origin_y = 1,
      enter = { opacity = 0, scale = 0.5, translate_y = -bh / 2 }, exit = { opacity = 0, scale = 0.5 },
      animate = { translate_x = style.quick, translate_y = style.quick, opacity = style.soft, scale = style.quick },
      ui.text(text, { size = 13, weight = "semibold", color = style.on_inverse }),
    }
  end
  return Box {
    id = t.id, width = width, height = handle_h, cursor = "pointer", radius = style.round(handle_h / 2),
    on_drag = function(x, _, phase)
      if phase == "start" then dragging.value = id elseif phase == "end" then dragging.value = nil end
      set(x)
    end,
    on_scroll = function(down) set(value - down * step * 5) end,
    -- Tab stops at it (it has on_drag): Left and Right move it a twentieth, Home and End to the ends.
    on_key = function(key)
      local to = key == "Left" and value - 0.05 or key == "Right" and value + 0.05
                 or key == "Home" and 0 or key == "End" and 1
      if not to then return false end
      set(to)
      return true
    end,
    Row {
      width = width, height = handle_h, align = "center",
      Row {
        width = used, height = track, background = style.primary, align = "center",
        radius = { outer, inner, inner, outer }, padding = { 0, 0, 0, math.floor(track * 0.3) }, clip = true,
        animate = { width = style.quick },
        icon_inside and Icon { t.icon, size = math.floor(track * 0.5), fill = 1, color = style.on_primary } or nil,
      },
      Box { width = gap },
      Box { width = handle_w, height = handle_h, radius = style.round(2), background = style.primary,
            pressed = { width = 2 }, animate = { width = style.quick } },
      Box { width = gap },
      Row {
        width = left, height = track, background = style.secondary_container, align = "center",
        radius = { inner, outer, outer, inner }, padding = { 0, 0, 0, math.floor(track * 0.3) }, clip = true,
        animate = { width = style.quick },
        (t.icon and not icon_inside) and Icon { t.icon, size = math.floor(track * 0.5), fill = 1,
                                               color = style.on_secondary_container } or nil,
      },
    },
    bubble,
  }
end

-- Material 3 Expressive's progress: a wavy line (or ring = true, a wavy
-- ring of size) to value, a flat track after. wavy = false keeps it
-- straight; playing = false eases the wave flat (paused media), and speed
-- makes it travel.
function ui.progress(t)
  local value = math.max(0, math.min(1, t.value or 0))
  local amplitude = (t.wavy == false or t.playing == false or not style.animation.waves) and 0
                    or (t.amplitude or (t.ring and 1.5 or 3))
  if t.ring then
    local size = t.size or 48
    return Arc { id = t.id, width = size, height = size, from = 0, to = value, thickness = t.thickness or 4,
                 color = t.color or style.primary, track = t.track or style.secondary_container, amplitude = amplitude,
                 waves = t.waves or math.max(5, math.floor(size / 7)), speed = t.speed or 0,
                 animate = { to = style.quick, amplitude = style.slide } }
  end
  return Wave { id = t.id, width = t.width or 220, height = (t.thickness or 4) + 2 * amplitude + 4,
                progress = value, thickness = t.thickness or 4, amplitude = amplitude,
                color = t.color, track = t.track,
                wavelength = t.wavelength or 32, speed = t.speed or 0,
                animate = { progress = style.quick, amplitude = style.slide } }
end

-- Material 3 Expressive's loading indicator: a shape that turns and
-- becomes the next shape every 0.8 s (soft burst, cookie, pentagon, pill,
-- sunny, cookie, circle), in a primary container circle unless contained
-- is false. Made at the top of a file (it has a clock: one for all of a
-- component's indicators, which moves only while one was built lately);
-- what it returns goes in the tree, in a binding or not, and t can be
-- changed per use: spinner { size = 22 }.
local loading_step = state(0)
local loading_timer, loading_seen = nil, -10
local loading_shapes = { "soft_burst", "cookie9", "pentagon", "pill", "sunny", "cookie4", "circle" }
function ui.loading(defaults)
  defaults = defaults or {}
  if not loading_timer then
    loading_timer = callia.every(0.8, function()
      if os.time() - loading_seen <= 2 then loading_step.value = loading_step.value + 1 end
    end)
  end
  local function view(t)
    t = t or {}
    for k, v in pairs(defaults) do if t[k] == nil then t[k] = v end end
    local size = t.size or 48
    local contained = t.contained ~= false
    local inner = math.floor(size * (contained and 0.7 or 1) + 0.5)
    return function()
      loading_seen = os.time()
      local step = loading_step.value
      local still = style.reduced_motion
      return Box {
        id = t.id, width = size, height = size, radius = size / 2, justify = "center", align = "center",
        background = contained and (t.background or style.primary_container) or style.clear,
        Box {
          id = (t.id or "loading") .. ":shape", width = inner, height = inner,
          shape = loading_shapes[step % #loading_shapes + 1],
          background = t.color or (contained and style.on_primary_container or style.primary),
          -- A leap of a quarter turn each step, and the slow turn between.
          rotation = still and 0 or step * 114,
          scale = (not still and step % 2 == 1) and 1.06 or 1,
          animate = { shape = style.morph or nil, rotation = ease { duration = 0.5, curve = "in-out" },
                      scale = style.quick },
        },
      }
    end
  end
  return view
end

-- Material 3 Expressive's snackbar: a pill on the inverse surface at the
-- bottom of what it's put over (a Box's last child), rising as it fades
-- in. t: { id, text, icon, action = "Undo", on_action, on_close }; nil text
-- is none.
function ui.snackbar(t)
  if not t or not t.text then return nil end
  local id = t.id or "snackbar"
  return Column {
    self = "stretch", justify = "end", align = "center", padding = { 0, 24, t.bottom or 24, 24 },
    Row {
      id = id .. ":" .. t.text, height = 52, gap = 12, align = "center", padding = { 0, 8, 0, 16 },
      max_width = t.max_width or 560, radius = style.round(18),
      background = style.inverse, shadow = style.shadow_high,
      enter = style.reduced_motion and { opacity = 0 } or { opacity = 0, translate_y = 20 },
      exit = { opacity = 0, translate_y = style.reduced_motion and 0 or 12 },
      animate = { opacity = ease { duration = 0.24, curve = "out" },
                  translate_y = ease { duration = 0.36, curve = "out" } },
      on_click = function() end, -- Not through to what's under it.
      t.icon and Icon { t.icon, size = 20, fill = 1, color = style.inverse_primary } or nil,
      -- Cut short to leave the action and the close button their room.
      ui.text(t.text, { size = 14, weight = "medium", color = style.on_inverse, grow = 1, max_lines = 1,
                        max_width = (t.max_width or 560) - 24 - (t.icon and 32 or 0) - (t.action and 110 or 0)
                                    - (t.on_close and 48 or 0) }),
      t.action and Box {
        id = id .. ":action", height = 36, padding = { 0, 12 }, radius = style.round(18), justify = "center",
        align = "center", cursor = "pointer",
        hovered = { background = callia.alpha(style.inverse_primary, 0.14) }, pressed = style.squeeze(18),
        animate = { background = style.soft, scale = style.quick },
        on_click = function() if t.on_action then t.on_action() end end,
        ui.text(t.action, { size = 14, weight = "bold", color = style.inverse_primary }),
      } or nil,
      t.on_close and Box {
        id = id .. ":close", width = 36, height = 36, radius = style.round(18), justify = "center",
        align = "center", cursor = "pointer",
        hovered = { background = callia.alpha(style.on_inverse, 0.12) }, pressed = style.squeeze(18),
        animate = { background = style.soft, scale = style.quick },
        on_click = t.on_close,
        Icon { "close", size = 18, color = style.on_inverse },
      } or nil,
    },
  }
end

-- A window's snackbars, one at a time: toasts.show(text, { icon, action,
-- on_action, seconds = 4 }) shows one, a newer one taking its place;
-- toasts.view() goes last in a Box over the window's content.
function ui.toasts()
  local current = state(nil)
  local timer
  local function close()
    if timer then timer:stop() timer = nil end
    current.value = nil
  end
  local toasts = {}
  function toasts.show(text, options)
    options = options or {}
    if timer then timer:stop() end
    local toast = { text = text, icon = options.icon, action = options.action }
    toast.on_action = function()
      close()
      if options.on_action then options.on_action() end
    end
    current.value = toast
    timer = callia.after(options.seconds or (options.action and 6 or 4), function()
      timer = nil
      if current.value == toast then current.value = nil end
    end)
  end
  toasts.close = close
  function toasts.view(t)
    t = t or {}
    return function()
      local toast = current.value
      if not toast then return nil end
      return ui.snackbar { id = t.id, text = toast.text, icon = toast.icon, action = toast.action,
                           on_action = toast.on_action, on_close = close, bottom = t.bottom }
    end
  end
  return toasts
end

-- Material 3 Expressive's connected button group: a row of choices, one
-- chosen. Each is a tonal button of its own, 2 px from the next, the group's
-- outer corners round and the inner ones tight; the chosen one is fully
-- round, a little wider (its neighbours give it room), and the primary pill
-- under it travels there from the last one. An option is { value, "Label" },
-- with an icon as its third entry or icon = "name". small: 32 high, not 40.
function ui.segmented(t)
  local items = {}
  local function id_of(option) return (t.id or "segmented") .. ":" .. tostring(option[1]) end
  local height = t.small and 32 or 40
  local round, tight = style.round(height / 2), style.round(height <= 32 and 6 or 8)
  local count = #t.options
  for i, option in ipairs(t.options) do
    local chosen = option[1] == t.value
    local icon = option.icon or option[3]
    local left = (chosen or i == 1) and round or tight
    local right = (chosen or i == count) and round or tight
    local ink = chosen and style.on_primary or style.on_surface
    local turn = ease { duration = 0.18, curve = "in-out" }
    items[#items + 1] = Box {
      id = id_of(option),
      -- Tab to an option, then Left and Right choose the one beside it, and the focus goes along.
      on_key = function(key)
        local next = t.options[i + (key == "Right" and 1 or key == "Left" and -1 or 0)]
        if next == option or (key ~= "Left" and key ~= "Right") then return false end
        if next then
          if t.on_change then t.on_change(next[1]) end
          callia.focus(id_of(next))
        end
        return true
      end,
      height = height, radius = { left, right, right, left }, cursor = "pointer", align = "center",
      background = style.container_high,
      hovered = not chosen and { background = style.hover(style.container_high, style.on_surface) } or nil,
      pressed = style.squeeze(height / 2),
      animate = { background = style.soft, radius = style.quick, width = style.quick, scale = style.quick },
      on_click = function() if t.on_change and not chosen then t.on_change(option[1]) end end,
      -- One indicator for the group: built in whichever option is chosen, it
      -- travels there from the last one, stretching on the way.
      chosen and indicator((t.id or "segmented") .. ":indicator", round, style.primary) or nil,
      -- An id of its own: the indicator before it comes and goes, and the
      -- label's colour has to turn as the indicator arrives, not at once.
      Row { id = id_of(option) .. ":label", self = "stretch", align = "center", justify = "center", gap = 6,
            padding = { 0, chosen and 18 or 14 },
        icon and Icon { icon, id = id_of(option) .. ":icon", size = height <= 32 and 16 or 18,
                        fill = chosen and 1 or 0, color = ink, animate = { fill = style.soft, color = turn } } or false,
        ui.text(option[2], { id = id_of(option) .. ":text", size = 13, weight = "semibold", color = ink,
                             animate = { color = turn } }) },
    }
  end
  return Row { id = t.id, gap = 2, align = "center", items }
end

-- A number stepper, Expressive's connected buttons: − the value +, the
-- outer corners round and the inner ones tight; the number rolls as it
-- changes, and an end stops at min or max. t: value, min, max, step (1),
-- on_change(value), format(value) for what shows ("26 px"), width of the
-- middle (56), small (32 high, not 40), id.
function ui.stepper(t)
  local id = t.id or "stepper"
  local h = t.small and 32 or 40
  local step = t.step or 1
  local value = t.value or 0
  local round, tight = style.round(h / 2), style.round(h <= 32 and 6 or 8)
  local function clamp(v)
    if t.min and v < t.min then v = t.min end
    if t.max and v > t.max then v = t.max end
    return v
  end
  local function end_button(which, icon, enabled, radius)
    return Box {
      id = id .. ":" .. which, width = h + 4, height = h, radius = radius, justify = "center", align = "center",
      background = style.container_high, cursor = enabled and "pointer" or nil, opacity = enabled and 1 or 0.38,
      hovered = enabled and { background = style.hover(style.container_high, style.on_surface) } or nil,
      pressed = enabled and style.squeeze(h / 2, 0.94) or nil,
      animate = { background = style.soft, scale = style.quick, radius = style.quick, opacity = style.soft },
      on_click = enabled and function()
        local v = clamp(value + (which == "up" and step or -step))
        if v ~= value and t.on_change then t.on_change(v) end
      end or nil,
      Icon { icon, size = h <= 32 and 18 or 20, weight = 600, color = style.on_surface },
    }
  end
  local shown = t.format and t.format(value) or tostring(value)
  return Row {
    id = id, gap = 2, align = "center",
    end_button("down", "remove", not t.min or value > t.min, { round, tight, tight, round }),
    Box { id = id .. ":value", min_width = t.width or 56, height = h, padding = { 0, 10 }, radius = tight,
          justify = "center", align = "center", background = style.container_high,
          ui.roll { shown, id = id .. ":number", size = h <= 32 and 14 or 16, weight = 650, color = style.on_surface } },
    end_button("up", "add", not t.max or value < t.max, { tight, round, round, tight }),
  }
end

-- Expressive's split button: a main action joined to a chevron that opens a
-- menu of the others, the chevron turning while it's open. t: "Label", icon,
-- on_click, kind (tonal by default, as ui.button), open (a state, as
-- ui.menu's), items (ui.menu's entries), id.
function ui.split_button(t)
  local kind = control_colors(t.kind or "tonal")
  local id = t.id or "split"
  local h = t.height or 40
  local round, tight = style.round(h / 2), style.round(4)
  local open = t.open.value
  local menu = { open = t.open, id = id .. ":menu", place = "below", width = t.menu_width or 200 }
  for i, item in ipairs(t.items or {}) do menu[i] = item end
  return Row {
    id = id, gap = 2, align = "center",
    Row {
      id = id .. ":main", height = h, gap = 6, align = "center", padding = { 0, 16, 0, t.icon and 12 or 16 },
      radius = { round, tight, tight, round }, background = kind.background, cursor = "pointer",
      hovered = { background = kind.hovered }, pressed = style.squeeze(h / 2, 0.97),
      animate = { background = style.soft, scale = style.quick, radius = style.quick },
      on_click = t.on_click,
      t.icon and Icon { t.icon, size = 18, weight = 600, color = kind.text } or nil,
      ui.text(t[1], { id = id .. ":label", size = 13, weight = "semibold", color = kind.text }),
    },
    Box {
      id = id .. ":more", width = h - 4, height = h, justify = "center", align = "center", cursor = "pointer",
      -- Open, it's fully round, as a toggled button is.
      radius = open and { round, round, round, round } or { tight, round, round, tight },
      background = kind.background, hovered = { background = kind.hovered }, pressed = { scale = 0.95 },
      animate = { background = style.soft, scale = style.quick, radius = style.quick },
      on_click = function() t.open.value = not t.open.value end,
      Icon { "keyboard_arrow_down", id = id .. ":chevron", size = 20, color = kind.text,
             rotation = open and 180 or 0, animate = { rotation = style.quick } },
      ui.menu(menu),
    },
  }
end

-- A toolbar: a row of buttons in a pill, for a page's header. Its children
-- are the buttons (ui.icon_button, ui.button { kind = "text" }, ...).
function ui.toolbar(t)
  local row = { id = t.id, gap = 2, padding = 4, align = "center", radius = style.round(24),
                background = t.background or style.container }
  for i = 1, maxn(t) do if t[i] then row[#row + 1] = t[i] end end
  return Row(row)
end

-- An app's own title bar, for a Window with decorations = false: the icon and
-- title, the widgets given, then minimize, maximize and close. Dragging it
-- moves the window, a double click maximizes it and a right click opens the
-- compositor's window menu.
local bar_press, bar_at, bar_clicked = false, nil, nil
local function window_button(id, icon, on_click, danger, size)
  return Box {
    id = "title-bar:" .. id, width = 32, height = 32, radius = style.round(16), cursor = "pointer",
    background = style.clear,
    hovered = { background = danger and style.danger or style.hover(style.window, style.on_surface) },
    pressed = style.squeeze(16, 0.92),
    animate = { background = style.soft, scale = style.quick, radius = style.quick },
    on_click = function(button) if button == "left" then on_click() end end,
    Icon { icon, size = size or 18, color = style.on_variant, hovered = danger and { color = style.on_danger } or nil },
  }
end
function ui.title_bar(t)
  local row = {
    id = t.id or "title-bar", height = t.height or 48, self = "stretch", align = "center", gap = 4,
    padding = { 0, 8, 0, 18 }, cursor = "default",
    on_press = function(button)
      if button == "right" then bar_press = false callia.window("menu") return end
      if button ~= "left" then return end
      if bar_clicked then
        bar_clicked:stop()
        bar_clicked, bar_press = nil, false
        callia.window("maximize")
        return
      end
      bar_clicked = callia.after(0.4, function() bar_clicked = nil end)
      bar_press, bar_at = true, nil
    end,
    on_release = function() bar_press = false end,
    on_hover = function(inside) if not inside then bar_press = false end end,
    -- Only once it's dragged a little, so a double click isn't a move.
    on_motion = function(x, y)
      if not bar_press then return end
      bar_at = bar_at or { x, y }
      if math.abs(x - bar_at[1]) + math.abs(y - bar_at[2]) > 4 then
        bar_press = false
        callia.window("move")
      end
    end,
    t.icon and Icon { t.icon, size = 20, color = style.primary } or Spacer { width = 0 },
    ui.text(t.title, { size = 15, weight = "semibold" }),
    Spacer {},
  }
  for i = 1, maxn(t) do if t[i] then row[#row + 1] = t[i] end end
  row[#row + 1] = window_button("minimize", "remove", function() callia.window("minimize") end)
  row[#row + 1] = window_button("maximize", screen.maximized and "close_fullscreen" or "crop_square",
                                function() callia.window("maximize") end, false, 15)
  row[#row + 1] = window_button("close", "close", callia.quit, true)
  row.opacity = screen.active and 1 or 0.6
  row.animate = { opacity = style.soft }
  return Row(row)
end

-- What a Window with decorations = false holds: rounded, with a thin edge,
-- and square when it's maximized or tiled.
function ui.frame(t)
  local whole = screen.maximized
  local column = { id = t.id or "frame", self = "stretch", align = "stretch", clip = true, background = style.window,
                   radius = whole and 0 or style.round(16), border = whole and 0 or 1, border_color = style.outline }
  for i = 1, maxn(t) do if t[i] then column[#column + 1] = t[i] end end
  return Column(column)
end

-- Material 3's text field: filled (default; a tinted box with a line along
-- its foot) or outlined, a label over what's typed, a leading and a trailing
-- icon, and supporting text under it (error = "..." turns it the danger
-- colour and says why). on_submit(text) on Enter, on_change(text) at every
-- edit; secret for passwords.
function ui.field(t)
  local outlined = t.kind == "outlined"
  local failing = t.error ~= nil and t.error ~= false
  local accent = failing and style.danger or style.primary
  local line = failing and style.danger or style.on_variant
  local label = t.label and ui.text(t.label, { size = 11, weight = "semibold", color = failing and style.danger or style.on_variant })
  local box = Row {
    id = t.id, width = t.width or 240, height = t.label and 52 or 40, gap = 10,
    padding = { 0, t.trailing and 6 or 14, 0, t.icon and 12 or 14 }, cursor = "text", align = "center",
    radius = outlined and style.round(10) or { style.round(10), style.round(10), 0, 0 },
    background = outlined and style.clear or style.container_high,
    border = outlined and 1 or 0, border_color = outlined and (failing and style.danger or style.strong_outline) or nil,
    hovered = not outlined and { background = style.hover(style.container_high, style.on_surface) } or nil,
    animate = { background = style.soft },
    t.icon and Icon { t.icon, size = 20, color = style.on_variant } or nil,
    Column {
      grow = 1, gap = 1, align = "stretch", justify = "center",
      label,
      Input {
        id = (t.id or "field") .. ":input", self = "stretch", value = t.value, placeholder = t.placeholder, secret = t.secret,
        font = style.font, size = 14, color = style.on_surface, placeholder_color = style.on_variant,
        cursor_color = accent, selection_color = callia.alpha(accent, 0.3),
        on_submit = t.on_submit, on_change = t.on_change, focus = t.focus,
      },
    },
    t.trailing,
  }
  local foot = (t.error and t.error ~= true and t.error) or t.supporting
  if outlined and not foot then return box end
  -- A Column's children stop at the first nil: build the list.
  local parts = { box }
  if not outlined then
    parts[#parts + 1] = Box { width = t.width or 240, height = 1, background = line, translate_y = -4 }
  end
  if foot then
    parts[#parts + 1] = Row { padding = { 0, 14 }, gap = 4, align = "center",
                              failing and Icon { "error", size = 14, fill = 1, color = style.danger } or false,
                              ui.text(foot, { size = 11, color = failing and style.danger or style.on_variant }) }
  end
  return Column { gap = 4, width = t.width or 240, parts }
end

-- Material 3's search bar: a pill with a search icon, what's typed, and a
-- clear button once there's something; leading and trailing replace the
-- icon and add to the end (an avatar, a menu).
function ui.search(t)
  local value = t.value or ""
  return Row {
    id = t.id, width = t.width, grow = t.grow, height = t.height or 48, gap = 12, align = "center",
    padding = { 0, 6, 0, 16 }, radius = style.round((t.height or 48) / 2), cursor = "text",
    background = t.background or style.container_high,
    t.leading or Icon { "search", size = 22, color = style.on_variant },
    Input {
      id = (t.id or "search") .. ":input", grow = 1, value = t.value, placeholder = t.placeholder or "Search",
      font = style.font, size = 15, color = style.on_surface, placeholder_color = style.on_variant,
      cursor_color = style.primary, selection_color = callia.alpha(style.primary, 0.3),
      on_submit = t.on_submit, on_change = t.on_change, focus = t.focus,
    },
    (value ~= "" and t.on_change) and ui.icon_button { "close", size = 36, on_click = function()
      t.on_change("")
    end } or nil,
    t.trailing,
  }
end

-- A tooltip's parts, for a widget of your own: tip.on_hover as its
-- on_hover, tip.popup among its children, tip.hide() from its on_click
-- (Material's tooltips go when it's pressed). text is shown in a small
-- inverse pill on the place side (above) once the pointer has rested on it
-- for delay (0.5 s); it takes nothing, so the pointer, clicks and the
-- keyboard go on as without it. key tells tooltips apart (the text by
-- default). Make it in the build, as any widget.
local tip_timer
function ui.tip(text, options)
  options = options or {}
  local key = tostring(options.key or text)
  local tip = { text = text, place = options.place or "above" }
  local function stop()
    if tip_timer then tip_timer:stop() tip_timer = nil end
  end
  function tip.hide()
    stop()
    if tip_shown.value == key then tip_shown.value = nil end
  end
  function tip.on_hover(inside)
    if inside then
      stop()
      tip_timer = callia.after(options.delay or 0.5, function() tip_timer = nil tip_shown.value = key end)
    else
      tip.hide()
    end
  end
  tip.popup = function()
    if tip_shown.value ~= key or not tip.text or tip.text == "" then return nil end
    return Popup {
      passive = true, place = tip.place, offset = 8,
      padding = { 5, 10 }, radius = style.round(8), background = style.inverse,
      enter = { opacity = 0, scale = 0.9 }, exit = { opacity = 0 },
      animate = { opacity = ease { duration = 0.12, curve = "out" }, scale = style.quick },
      ui.text(tip.text, { size = 12, weight = "medium", color = style.on_inverse, max_width = 320, wrap = true }),
    }
  end
  return tip
end

-- A tooltip around a widget: { "Text", widget, place, delay, id }.
function ui.tooltip(t)
  local tip = ui.tip(t[1], { key = t.id, place = t.place, delay = t.delay })
  return Box {
    id = "tooltip:" .. tostring(t.id or t[1]), grow = t.grow, self = t.self,
    on_hover = tip.on_hover,
    t[2],
    tip.popup,
  }
end

-- Material 3's menu, as a Popup: put it in the widget that opens it, and it
-- shows while open.value is true. Items: { "Label", icon, on_click,
-- trailing (a shortcut's text), danger, selected, disabled }, or "-" for a
-- divider. Choosing one closes it.
function ui.menu(t)
  local open = t.open
  return function()
    if not open.value then return nil end
    local rows = {}
    for i, item in ipairs(t) do
      if item == "-" then
        rows[#rows + 1] = Box { height = 9, self = "stretch", align = "center",
                                Box { height = 1, self = "stretch", background = style.outline } }
      else
        local color = item.disabled and callia.alpha(style.on_surface, 0.38)
                      or item.danger and style.danger or style.on_surface
        rows[#rows + 1] = Row {
          id = (t.id or "menu") .. ":" .. i, height = 44, gap = 12, padding = { 0, 16, 0, 12 }, align = "center",
          self = "stretch", radius = style.round(10), cursor = not item.disabled and "pointer" or nil,
          background = item.selected and style.secondary_container or style.clear,
          hovered = not item.disabled and { background = style.hover(item.selected and style.secondary_container
                                                                     or style.container, style.on_surface) } or nil,
          -- The rows come in one after another as it unfolds.
          enter = style.stagger_from,
          animate = style.stagger(math.min(i, 8), { background = style.soft }),
          on_click = not item.disabled and function()
            open.value = false
            if item.on_click then item.on_click() end
          end or nil,
          item.icon and Icon { item.icon, size = 20, fill = item.selected and 1 or 0,
                               color = item.selected and style.on_secondary_container or (item.danger and color or style.on_variant) }
            or (t.icons and Box { width = 20 }) or nil,
          ui.text(item[1], { size = 14, weight = item.selected and "semibold" or nil, grow = 1,
                             color = item.selected and style.on_secondary_container or color }),
          item.trailing and ui.text(item.trailing, { size = 12, color = style.on_variant }) or nil,
        }
      end
    end
    -- It unfolds from the edge that touches what opened it.
    local place = t.place or "below"
    local from_x = place == "right" and 0 or place == "left" and 1 or 0.5
    local from_y = place == "above" and 1 or (place == "below" and 0 or 0.5)
    return Popup {
      place = place, offset = t.offset or 4, origin_x = from_x, origin_y = from_y,
      on_close = function() open.value = false end,
      min_width = t.width or 200, padding = 6, gap = 2, radius = style.round(16),
      background = style.container, shadow = style.shadow,
      enter = style.animation.opening
                and { opacity = 0, scale = 0.86, translate_y = place == "above" and 6 or place == "below" and -6 or 0 }
                or { opacity = 0 },
      exit = { opacity = 0, scale = 0.94 },
      animate = { opacity = ease { duration = 0.14, curve = "out" }, scale = style.quick, translate_y = style.quick },
      -- Past max_height, the rows scroll.
      t.max_height and #rows * 46 > t.max_height
        and Scroll { id = (t.id or "menu") .. ":scroll", height = t.max_height, fade = style.edge_fade,
                     Column { gap = 2, align = "stretch", rows } }
        or rows,
    }
  end
end

-- The scrim behind a modal panel or sheet: the screen dimmed, a click on it
-- calls on_click (close what it's behind). Put it first in a full-screen Box.
function ui.scrim(t)
  t = t or {}
  return Box {
    self = "stretch", grow = 1, width = t.width, height = t.height,
    background = t.opacity and callia.alpha(style.scrim, t.opacity) or style.scrim,
    enter = { opacity = 0 }, exit = { opacity = 0 }, animate = { opacity = style.soft },
    on_click = t.on_click or function() end,
  }
end

-- Material 3's date picker: a month of days, today ringed, value (a
-- { year, month, day }) filled; the month moves with the arrows or the
-- wheel. on_change({ year, month, day }). first_weekday: 1 Monday (the
-- default), 7 Sunday.
function ui.date_picker(t)
  local key = tostring(t.id or "date")
  local now = os.date("*t")
  local value = t.value
  local function shown()
    return picker_months.value[key]
      or { year = value and value.year or now.year, month = value and value.month or now.month }
  end
  local first_weekday = t.first_weekday or 1
  local function move(by)
    local at = shown()
    local m = at.month + by
    local y = at.year + (m > 12 and 1 or m < 1 and -1 or 0)
    local months = {}
    for k, v in pairs(picker_months.value) do months[k] = v end
    months[key] = { year = y, month = (m - 1) % 12 + 1 }
    picker_months.value = months
  end
  return function()
    local at = shown()
    local y, m = at.year, at.month
    local first = os.time({ year = y, month = m, day = 1, hour = 12 })
    local days = tonumber(os.date("%d", os.time({ year = y, month = m + 1, day = 0, hour = 12 })))
    local weekday = tonumber(os.date("%u", first)) -- 1 Monday ... 7 Sunday.
    local lead = (weekday - first_weekday) % 7
    local names, rows = {}, {}
    for i = 0, 6 do
      local d = os.time({ year = 2024, month = 1, day = 1 + (first_weekday - 1 + i) % 7, hour = 12 }) -- 2024-01-01 is a Monday.
      names[#names + 1] = Box { width = 40, height = 32, justify = "center", align = "center",
                                ui.text(os.date("%a", d):sub(1, 1), { size = 12, weight = "semibold", color = style.on_variant }) }
    end
    local cells = {}
    for _ = 1, lead do cells[#cells + 1] = Box { width = 40, height = 40 } end
    for d = 1, days do
      local chosen = value and value.year == y and value.month == m and value.day == d
      local today = now.year == y and now.month == m and now.day == d
      cells[#cells + 1] = Box {
        id = key .. ":" .. d, width = 40, height = 40, radius = style.round(20), cursor = "pointer", justify = "center", align = "center",
        background = chosen and style.primary or style.clear,
        border = (today and not chosen) and 1 or 0, border_color = style.primary,
        hovered = not chosen and { background = callia.alpha(style.on_surface, 0.08) } or nil,
        animate = { background = style.soft },
        on_click = function() if t.on_change then t.on_change({ year = y, month = m, day = d }) end end,
        ui.text(tostring(d), { size = 14, weight = (chosen or today) and "semibold" or nil,
                               color = chosen and style.on_primary or today and style.primary or style.on_surface }),
      }
    end
    for i = 1, #cells, 7 do
      local row = {}
      for j = i, math.min(i + 6, #cells) do row[#row + 1] = cells[j] end
      rows[#rows + 1] = Row { gap = 0, row }
    end
    return Column {
      id = t.id, gap = 4, padding = { 8, 12, 12, 12 }, radius = style.round(24), background = t.background or style.container,
      on_scroll = function(down) move(down > 0 and 1 or -1) end,
      Row { align = "center", padding = { 0, 0, 0, 12 },
        ui.text(os.date("%B %Y", first), { size = 14, weight = "semibold", grow = 1 }),
        ui.icon_button { "chevron_left", size = 40, on_click = function() move(-1) end },
        ui.icon_button { "chevron_right", size = 40, on_click = function() move(1) end } },
      Row { gap = 0, names },
      rows,
    }
  end
end

-- Material 3's time picker, as its input form: the hour and the minute in
-- big tiles, each changed by the wheel, Up and Down, or the arrows beside
-- it; twelve = true adds AM and PM. value { hour, minute } (0 to 23),
-- on_change({ hour, minute }); step for the minutes (1).
function ui.time_picker(t)
  local value = t.value or { hour = 0, minute = 0 }
  local step = t.step or 1
  local function set(hour, minute)
    if t.on_change then t.on_change({ hour = hour % 24, minute = minute % 60 }) end
  end
  local function tile(which, text, selected)
    local function by(n)
      if which == "hour" then set(value.hour + n, value.minute)
      else set(value.hour, value.minute + n * step) end
    end
    return Column {
      gap = 2, align = "center",
      ui.icon_button { "keyboard_arrow_up", size = 32, on_click = function() by(1) end },
      Box {
        id = (t.id or "time") .. ":" .. which, width = 96, height = 80, radius = style.round(12),
        justify = "center", align = "center", cursor = "pointer",
        background = selected and style.primary_container or style.container_high,
        on_scroll = function(down) by(down > 0 and -1 or 1) end,
        on_key = function(key)
          if key == "Up" then by(1) return true elseif key == "Down" then by(-1) return true end
          return false
        end,
        on_drag = function() end, -- Makes it a Tab stop.
        ui.text(text, { size = 48, weight = "regular",
                        color = selected and style.on_primary_container or style.on_surface }),
      },
      ui.icon_button { "keyboard_arrow_down", size = 32, on_click = function() by(-1) end },
    }
  end
  local hour = value.hour
  local shown_hour = t.twelve and ((hour % 12 == 0) and 12 or hour % 12) or hour
  local pm = hour >= 12
  return Row {
    id = t.id, gap = 8, align = "center", padding = 16, radius = style.round(24),
    background = t.background or style.container,
    tile("hour", string.format(t.twelve and "%d" or "%02d", shown_hour), true),
    ui.text(":", { size = 48, color = style.on_surface }),
    tile("minute", string.format("%02d", value.minute), false),
    t.twelve and Column {
      gap = 0, radius = style.round(10), border = 1, border_color = style.strong_outline, clip = true,
      Box { width = 52, height = 40, justify = "center", align = "center", cursor = "pointer",
            background = not pm and style.tertiary_container or style.clear,
            on_click = function() if pm then set(hour - 12, value.minute) end end,
            ui.text("AM", { size = 14, weight = "semibold", color = not pm and style.on_tertiary_container or style.on_variant }) },
      Box { width = 52, height = 1, background = style.strong_outline },
      Box { width = 52, height = 40, justify = "center", align = "center", cursor = "pointer",
            background = pm and style.tertiary_container or style.clear,
            on_click = function() if not pm then set(hour + 12, value.minute) end end,
            ui.text("PM", { size = 14, weight = "semibold", color = pm and style.on_tertiary_container or style.on_variant }) },
    } or nil,
  }
end

-- A list row: an icon, a title over a subtitle, and something at the end.
function ui.row(t)
  local on = t.selected
  local leading = t.leading
  if type(leading) == "string" then
    leading = Box {
      width = 40, height = 40, radius = style.round(20), justify = "center", align = "center",
      background = on and style.primary or style.secondary_container,
      animate = { background = style.soft },
      Icon { leading, size = 20, fill = on and 1 or 0, color = on and style.on_primary or style.on_secondary_container },
    }
  end
  return Row {
    id = t.id, padding = { 12, 16 }, gap = 14, radius = style.round(t.radius or 16), align = "center",
    min_height = 56, self = "stretch",
    background = on and style.secondary_container or style.clear,
    cursor = t.on_click and "pointer" or nil,
    hovered = t.on_click and { background = style.hover(on and style.secondary_container or style.container,
                                                         style.on_surface) } or nil,
    pressed = t.on_click and style.squeeze(t.radius or 16, 0.99) or nil,
    animate = { background = style.soft, scale = style.quick, radius = style.quick },
    on_click = t.on_click,
    leading or false,
    Column {
      grow = 1, gap = 2, align = "start",
      -- Both wrap at what the row leaves them (layout narrows a wrapping
      -- text to fit), so a long one never pushes the control out of sight;
      -- subtitle_width: the subtitle wraps there at most.
      -- info: more about it, in a tooltip on an ⓘ after the title.
      Row { gap = 6, align = "center",
        ui.text(t.title, { size = 15, weight = "medium", wrap = true, max_lines = 2,
                           color = on and style.on_secondary_container or style.on_surface }),
        t.info and ui.tooltip {
          t.info, id = (t.id or t.title) .. ":info",
          Icon { "info", size = 16, color = style.on_variant },
        } or false,
      },
      t.subtitle and ui.text(t.subtitle, { size = 12, color = on and style.on_secondary_container or style.on_variant,
                                           wrap = true, max_lines = 3, max_width = t.subtitle_width })
        or false,
    },
    t.trailing or false,
  }
end

-- A sidebar's entry: Material 3's navigation drawer item, a pill in the
-- secondary container when selected. badge: a count or a word at its end.
function ui.nav(t)
  local on = t.selected
  local base = t.id or "nav"
  return Box {
    id = t.id, height = 52, radius = style.round(26), cursor = "pointer", self = "stretch",
    background = style.clear,
    hovered = not on and { background = style.hover(style.surface, style.on_surface) } or nil,
    pressed = style.squeeze(26, 0.97),
    animate = { background = style.soft, scale = style.quick, radius = style.quick },
    on_click = t.on_click,
    -- group: the entries one indicator travels between ("nav" by default).
    on and indicator((t.group or "nav") .. ":indicator", style.round(26), style.secondary_container) or nil,
    Row {
      id = base .. ":content", self = "stretch", padding = { 0, 20, 0, 16 }, gap = 12, align = "center",
      Icon { t[1], size = 22, fill = on and 1 or 0, animate = { fill = style.soft, color = style.soft },
             color = on and style.on_secondary_container or style.on_variant },
      ui.text(t[2], { size = 14, weight = on and "semibold" or "medium", grow = 1, animate = { color = style.soft },
                      color = on and style.on_secondary_container or style.on_variant }),
      t.badge and ui.text(tostring(t.badge), { size = 12, weight = "semibold",
                                               color = on and style.on_secondary_container or style.on_variant }) or false,
    },
  }
end

-- A section that folds: its heading a button the width of the section,
-- the chevron turning; folded, the rows leave fading while the section
-- closes over them (a height from the content animates), and the heading
-- says summary (a string or a function) where it was. open: the first
-- state (true); the reader's choice is kept by id while callia runs.
local function collapsible(t, segments)
  local key = tostring(t.id or t[1])
  local function is_open()
    local v = folded.value[key]
    if v == nil then v = t.open ~= false end
    return v
  end
  local function toggle()
    local now = {}
    for k, v in pairs(folded.value) do now[k] = v end
    now[key] = not is_open()
    folded.value = now
  end
  return function()
    local open = is_open()
    local summary = t.summary
    if type(summary) == "function" then summary = summary() end
    local body = { gap = 2, align = "stretch" }
    if open then
      for i, segment in ipairs(segments) do
        segment.id = segment.id or (key .. ":segment:" .. i)
        segment.enter = segment.enter or { opacity = 0, translate_y = -8 }
        segment.exit = segment.exit or { opacity = 0 }
        segment.animate = segment.animate or { opacity = style.fade, translate_y = style.slide }
        body[#body + 1] = segment
      end
    end
    return Column {
      id = t.id, align = "stretch",
      Row {
        id = key .. ":heading", padding = { 6, 8, 6, 8 }, gap = 8, align = "center", self = "stretch",
        radius = style.round(14), cursor = "pointer", background = style.clear,
        hovered = { background = style.hover(style.surface, style.on_surface) },
        pressed = style.squeeze(14, 0.98),
        animate = { background = style.soft, scale = style.quick },
        on_click = toggle,
        t.icon and Icon { t.icon, size = 18, fill = 1, color = style.primary } or false,
        ui.text(t[1], { size = 13, weight = "semibold", color = style.primary }),
        Spacer {},
        not open and summary and ui.text(summary, { size = 12, color = style.on_variant,
                                                    enter = { opacity = 0 }, exit = { opacity = 0 },
                                                    animate = { opacity = style.fade } }) or false,
        Icon { "expand_more", size = 20, color = style.on_variant,
               rotation = open and 180 or 0, animate = { rotation = style.slide } },
      },
      Column { id = key .. ":body", clip = true, align = "stretch", animate = { height = style.slide },
               Box { height = open and 8 or 0 }, Column(body) },
    }
  end
end

-- Actions shown only while the pointer is over what they act on: a row's
-- close or delete. reveal.on_hover goes on the row (it hears its children
-- too); reveal.wrap(widget, also) is the action, faded out and a little
-- smaller until then, or while also() (a function, or a value) is true:
-- the row chosen by keys. Its own scope, so only it builds on hover.
function ui.reveal(key)
  key = tostring(key)
  local r = {}
  function r.on_hover(inside)
    if inside then revealed.value = key
    elseif revealed.value == key then revealed.value = nil end
  end
  function r.shown() return revealed.value == key end
  function r.wrap(widget, also)
    return function()
      local on = revealed.value == key
      if type(also) == "function" then on = on or also() else on = on or also == true end
      return Box {
        id = key .. ":reveal", opacity = on and 1 or 0, scale = on and 1 or 0.8,
        animate = { opacity = style.fade, scale = style.quick },
        widget,
      }
    end
  end
  return r
end

-- A card swiped away: drag it toward the screen's edge (right, or left
-- with toward = -1) and it follows the pointer, fading; let go past
-- 35 % of its width and on_dismiss runs (its exit carries it off), short
-- of that it springs back. The other way it gives only a little. Returns
-- props to merge into the card: on_drag, translate_x, opacity; and
-- clicked(), false for the click that ends a swipe.
local swiped_key
function ui.swipe(key, width, on_dismiss, toward)
  key, toward = tostring(key), toward or 1
  local s = swiping.value
  local dx = s and s.key == key and s.dx or 0
  local r = {
    translate_x = dx,
    opacity = 1 - math.min(0.7, math.abs(dx) / width),
  }
  function r.on_drag(_, _, phase, sx)
    if phase == "start" then
      swiping.value = { key = key, dx = 0, start = sx }
      return
    end
    local now = swiping.value
    if not now or now.key ~= key then return end
    local d = (sx - now.start) * toward
    d = d < 0 and d * 0.2 or d -- Back the other way, it only gives.
    if phase == "end" then
      swiping.value = nil
      if math.abs(d) > 6 then
        swiped_key = key
        callia.after(0.1, function() if swiped_key == key then swiped_key = nil end end)
      end
      if d > width * 0.35 then on_dismiss() end
      return
    end
    swiping.value = { key = key, dx = d * toward, start = now.start }
  end
  function r.clicked() return swiped_key ~= key end
  return r
end

-- A shake, for something refused (a wrong password): when on, the widget
-- comes in from 18 px aside on a spring with little damping, so it swings
-- through its place a few times as it settles. It plays as the widget
-- enters: give it a new id for each refusal. Adds to props' enter and
-- animate and returns props; with reduced motion it does nothing.
function ui.shake(props, on)
  if not on or style.reduced_motion then return props end
  props.enter = props.enter or {}
  props.enter.translate_x = 18
  props.animate = props.animate or {}
  props.animate.translate_x = spring { stiffness = 900, damping = 10 }
  return props
end

-- Opens (true) or folds (false) the collapsible section of that id: for
-- a search result inside a folded one.
function ui.fold(id, open)
  local now = {}
  for k, v in pairs(folded.value) do now[k] = v end
  now[tostring(id)] = open
  folded.value = now
end

-- Material 3 Expressive's grouped list: a heading over rows, each in a
-- segment of its own a little apart, the group's outer corners round and
-- the inner ones tight. The rows can be functions (bindings), as anywhere
-- else. A section with no heading: { false, rows... }.
function ui.section(t)
  local rows = {}
  for i = 2, maxn(t) do
    if t[i] then rows[#rows + 1] = t[i] end
  end
  local outer, inner = style.round(t.radius or 22), style.round(6)
  local segments = {}
  local background = t.background or style.container
  for i, row in ipairs(rows) do
    local first, last = i == 1, i == #rows
    local top, bottom = first and outer or inner, last and outer or inner
    if type(row) == "table" and row.pair then
      -- ui.pair: two segments side by side, an equal share each.
      local a, b = row[1], row[2]
      segments[#segments + 1] = Row {
        id = row.id, self = "stretch", align = "stretch", gap = 2,
        Column { width = 0, grow = 1, align = "stretch", justify = "center", padding = t.padding or 4,
                 background = background, radius = { top, inner, inner, bottom }, a },
        Column { width = 0, grow = 1, align = "stretch", justify = "center", padding = t.padding or 4,
                 background = background, radius = { inner, top, bottom, inner }, b or false },
      }
    else
      segments[#segments + 1] = Column {
        self = "stretch", align = "stretch", padding = t.padding or 4, background = background,
        radius = { top, top, bottom, bottom },
        row,
      }
    end
  end
  if t.collapsible then return collapsible(t, segments) end
  return Column {
    id = t.id, gap = 8, align = "stretch",
    -- icon: a Material Symbol before the heading.
    t[1] and Row { padding = { 0, 8 }, gap = 8, align = "center",
                   t.icon and Icon { t.icon, size = 18, fill = 1, color = style.primary } or false,
                   ui.text(t[1], { size = 13, weight = "semibold", color = style.primary }) } or false,
    Column { gap = 2, align = "stretch", segments },
  }
end

-- Two of a section's rows side by side, each in its own segment with an
-- equal share of the width: for short settings, a switch each.
function ui.pair(a, b, id)
  return { pair = true, a, b, id = id }
end

-- Material 3's cards. kind: filled (default, a container on the surface),
-- elevated (with a shadow), outlined; on_click makes the whole card a
-- button. The children are what's in it; padding (16) and gap (8).
function ui.card(t)
  local kind = t.kind or "filled"
  local c = ui.colors()
  local background = t.background or (kind == "outlined" and style.clear)
                     or (kind == "elevated" and style.container_low) or style[ui.colors().nested] or style.container
  local card = {
    id = t.id, padding = t.padding or 16, gap = t.gap or 8, radius = style.round(t.radius or 20),
    width = t.width, height = t.height, grow = t.grow, self = t.self, align = t.align or "stretch",
    background = background,
    border = kind == "outlined" and 1 or 0, border_color = kind == "outlined" and c.outline or nil,
    shadow = kind == "elevated" and style.shadow or nil,
    cursor = t.on_click and "pointer" or nil,
    hovered = t.on_click and { background = style.hover(kind == "outlined" and c.background or background, c.content) } or nil,
    pressed = t.on_click and style.squeeze(t.radius or 20, 0.98) or nil,
    animate = t.on_click and { background = style.soft, scale = style.quick, radius = style.quick } or nil,
    on_click = t.on_click,
  }
  for i = 1, maxn(t) do
    if t[i] then card[#card + 1] = t[i] end
  end
  return Column(card)
end

-- A stat tile: a big number with its unit, a label under it, an icon, and
-- a bar or wavy progress for value (0 to 1) when given. kind: the surface
-- it's on (secondary_container by default).
function ui.stat(t)
  local kind = t.kind or "secondary_container"
  return ui.surface(kind, function()
    local c = ui.colors()
    return Column {
      id = t.id, width = t.width, grow = t.grow, gap = 6, padding = { 14, 16 }, radius = style.round(20),
      background = c.background, align = "stretch",
      Row { gap = 8, align = "center",
        t.icon and Icon { t.icon, size = 18, fill = 1, color = c.content } or false,
        ui.text(t.label, { size = 13, weight = "medium", color = c.variant, grow = 1 }) },
      Row { gap = 4, align = "end",
        ui.text(tostring(t.value), { size = t.size or 36, weight = "bold", stretch = 90 }),
        t.unit and ui.text(t.unit, { size = 15, weight = "semibold", color = c.variant, translate_y = -5 }) or false },
      t.progress and Wave { width = t.bar_width or 120, height = 10, self = "stretch", progress = t.progress,
                            thickness = 4, amplitude = t.wavy and 2 or 0, wavelength = 24,
                            color = c.content, track = callia.alpha(c.content, 0.2),
                            animate = { progress = style.quick } } or false,
    }
  end)
end

-- An empty state: an icon in a soft circle, a title, a line under it, and
-- an action (a widget, a button) to fill it.
-- A settings page's main pane (Material 3 Expressive's): a slab one step up
-- from the page, its header an icon in a Material shape, the title in the
-- rounded face and a subtitle that says the current value (or what the
-- pointer is over), trailing beside the title; then the children.
function ui.pane(t)
  local column = {
    id = t.id, width = t.width, padding = 20, gap = 16, radius = style.round(32), align = "stretch",
    background = style.container,
    Row {
      gap = 14, align = "center",
      Box { width = 48, height = 48, shape = t.shape or "cookie9", justify = "center", align = "center",
            background = style.primary_container, animate = { shape = style.morph },
            Icon { t.icon or "tune", size = 24, color = style.on_primary_container } },
      Column {
        grow = 1, width = 0, gap = 2, align = "start",
        ui.text(t.title, { size = 22, weight = "bold", round = 100, color = style.on_surface }),
        -- Wrapped, it gives way to the width it has: two lines at most.
        -- Wrapped to what the header leaves of the pane's width (a wrapped
        -- text with no width of its own would give all of it away).
        t.subtitle and ui.fade_text(t.subtitle, { id = (t.id or "pane") .. ":subtitle", size = 13, wrap = true,
                                                  max_lines = 2, color = style.on_variant,
                                                  max_width = t.width and math.max(120, t.width - 102 - (t.trailing_width or 0))
                                                    or nil }) or nil,
      },
      t.trailing,
    },
  }
  for i = 1, #t do column[#column + 1] = t[i] end
  return Column(column)
end

-- A feature as a tile rather than a switch row: off on a container with
-- the icon in a circle, on in the primary container with the icon in its
-- own shape on the primary. The summary says the live state; footer (a
-- widget) goes under it. A click anywhere toggles it.
-- An ornament: a large Material shape in the ink at about 8 %, behind a
-- hero tile's content and cut by its edge, its middle on the tile's corner
-- (corner: "bottom_right" by default, or "top_right", "bottom_left",
-- "top_left"), for a tile w by h. It turns a little and changes shape with
-- the tile's state (turn, shape), never on its own.
function ui.ornament(t)
  local size = t.size or math.floor(t.h * 1.15)
  local corner = t.corner or "bottom_right"
  local dx = corner:find("left") and -t.w / 2 or t.w / 2
  local dy = corner:find("top") and -t.h / 2 or t.h / 2
  return Box {
    id = t.id, width = size, height = size, shape = t.shape or "soft_burst", background = t.color,
    opacity = t.opacity or 0.08, translate_x = dx, translate_y = dy, rotation = t.turn or 0,
    animate = { shape = style.morph, background = style.soft, rotation = style.slide, opacity = style.soft },
  }
end

function ui.feature(t)
  local on = t.on
  local ink = on and style.on_primary_container or style.on_surface
  local background = on and style.primary_container or style.container
  local w, h = t.width or 300, t.height or 180
  return Box {
    id = t.id, width = t.width, height = h, clip = true,
    radius = style.round(32), cursor = "pointer", background = background,
    hovered = { background = style.hover(background, ink) }, pressed = style.squeeze(32, 0.98),
    animate = { background = style.soft, scale = style.quick, radius = style.quick },
    on_click = function() if t.on_change then t.on_change(not on) end end,
    -- Its own shape, large, behind it: turned and filled in while on.
    ui.ornament { id = t.id and (t.id .. ":ornament"), w = w, h = h, color = on and style.primary or ink,
                  shape = on and (t.shape or "cookie12") or "circle", turn = on and 30 or 0,
                  opacity = on and 0.12 or 0.05 },
    Column {
    width = t.width, height = h, self = "stretch", padding = { 18, 18, 18, 20 }, gap = 6,
    Row {
      align = "center",
      Box { width = 48, height = 48, shape = on and (t.shape or "cookie12") or "circle",
            justify = "center", align = "center",
            background = on and style.primary or style.secondary_container,
            animate = { shape = style.morph, background = style.soft },
            Icon { t.icon, size = 24, fill = on and 1 or 0, animate = { fill = style.soft },
                   color = on and style.on_primary or style.on_secondary_container } },
      Spacer {},
      ui.switch { id = t.id and (t.id .. ":switch"), on = on, on_change = t.on_change },
    },
    Spacer {},
    ui.text(t.title, { size = 18, weight = "bold", round = 100, color = ink }),
    -- Two lines kept for the summary, so tiles in a row keep their titles level.
    Column { height = 36, align = "start",
             ui.text(t.summary or "", { size = 13, color = ink, opacity = 0.8, wrap = true, max_lines = 2,
                                        max_width = t.width and (t.width - 38) or nil }) },
    t.footer,
    },
  }
end

-- Columns for n cells at least min wide in width: as many as fit, then
-- balanced over the rows that needs, so no row ends with one alone.
function ui.columns(n, width, min, gap)
  gap = gap or 8
  local most = math.max(1, math.floor((width + gap) / (min + gap)))
  local balanced = math.max(1, math.ceil(n / math.ceil(math.max(n, 1) / most)))
  -- Fewer columns where the last row would be less than half full.
  for cols = balanced, math.max(1, math.ceil(balanced / 2)), -1 do
    local last = n % cols
    if last == 0 or last >= cols / 2 then return cols end
  end
  return balanced
end

-- Columns as ui.columns, and the width of each cell: no wider than max,
-- so a grid on a wide page keeps its cells' size rather than swelling them.
function ui.cells(n, width, min, max, gap)
  gap = gap or 8
  local cols = ui.columns(n, width, min, gap)
  return cols, math.floor(math.min(max or width, (width - gap * (cols - 1)) / cols))
end

function ui.empty(t)
  if t.compact then
    -- In a panel: the icon plain (or t.leading, such as a spinner), one
    -- size for every panel's.
    return Column {
      id = t.id or "empty", gap = 8, padding = { 28, 16 }, align = "center", self = "stretch", grow = t.grow,
      enter = { opacity = 0 },
      t.leading or Icon { t.icon or "inbox", size = 32, color = style.on_variant },
      ui.text(t.title, { size = 14, weight = t.text and "semibold" or nil, color = t.text and style.on_surface or style.on_variant }),
      t.text and ui.text(t.text, { size = 12, color = style.on_variant, wrap = true, max_width = t.max_width or 280,
                                   align = "center" }) or false,
      t.action or false,
    }
  end
  return Column {
    id = t.id, gap = 10, padding = { 28, 16 }, align = "center", self = "stretch", grow = t.grow, justify = "center",
    Box { width = 72, height = 72, radius = 36, justify = "center", align = "center", shape = t.shape or "cookie9",
          background = style.secondary_container,
          Icon { t.icon or "inbox", size = 34, color = style.on_secondary_container } },
    ui.text(t.title, { size = 16, weight = "semibold" }),
    t.text and ui.text(t.text, { size = 13, color = style.on_variant, wrap = true, max_width = t.max_width or 280,
                                 align = "center" }) or false,
    t.action or false,
  }
end

-- Material 3's navigation rail: items as an icon in a pill (the selected
-- one's filled in the secondary container) over its label, a FAB or menu
-- button over them. items: { { value, icon, "Label", badge } }; on_change(value).
function ui.rail(t)
  local items = {}
  for i, item in ipairs(t.items) do
    local on = item[1] == t.value
    items[#items + 1] = Column {
      id = (t.id or "rail") .. ":" .. tostring(item[1]), gap = 4, align = "center", width = 80, cursor = "pointer",
      on_click = function() if t.on_change and not on then t.on_change(item[1]) end end,
      Box {
        width = 56, height = 32, radius = style.round(16), justify = "center", align = "center",
        background = style.clear,
        hovered = not on and { background = style.hover(style.surface, style.on_surface) } or nil,
        pressed = style.squeeze(16, 0.94),
        animate = { background = style.soft, scale = style.quick, radius = style.quick },
        on and indicator((t.id or "rail") .. ":indicator", style.round(16), style.secondary_container) or nil,
        Icon { item[2], id = (t.id or "rail") .. ":" .. tostring(item[1]) .. ":icon", size = 24, fill = on and 1 or 0,
               animate = { fill = style.soft, color = style.soft },
               color = on and style.on_secondary_container or style.on_variant },
        item[4] and Box { id = (t.id or "rail") .. ":" .. tostring(item[1]) .. ":badge", translate_x = 14, translate_y = -10, min_width = 16, height = 16, padding = { 0, 4 },
                          radius = 8, background = style.danger, justify = "center", align = "center",
                          ui.text(tostring(item[4]), { size = 10, weight = "bold", color = style.on_danger }) } or false,
      },
      ui.text(item[3], { size = 12, weight = on and "bold" or "medium", color = on and style.on_surface or style.on_variant }),
    }
  end
  return Column {
    id = t.id, width = 80, gap = 12, padding = { 16, 0 }, align = "center", self = "stretch",
    background = t.background or style.clear,
    t.top or false,
    t.top and Box { height = 8 } or false,
    items,
  }
end

-- Material 3's navigation bar, along the foot of a narrow window: the
-- rail's items in a row, each taking its share.
function ui.nav_bar(t)
  local items = {}
  for _, item in ipairs(t.items) do
    local on = item[1] == t.value
    items[#items + 1] = Column {
      id = (t.id or "navbar") .. ":" .. tostring(item[1]), grow = 1, gap = 4, align = "center", padding = { 12, 0, 16, 0 },
      cursor = "pointer",
      on_click = function() if t.on_change and not on then t.on_change(item[1]) end end,
      Box {
        width = 64, height = 32, radius = style.round(16), justify = "center", align = "center",
        background = style.clear,
        hovered = not on and { background = style.hover(style.container, style.on_surface) } or nil,
        pressed = style.squeeze(16, 0.94),
        animate = { background = style.soft, radius = style.quick, scale = style.quick },
        on and indicator((t.id or "navbar") .. ":indicator", style.round(16), style.secondary_container) or nil,
        Icon { item[2], id = (t.id or "navbar") .. ":" .. tostring(item[1]) .. ":icon", size = 24, fill = on and 1 or 0,
               animate = { fill = style.soft, color = style.soft },
               color = on and style.on_secondary_container or style.on_variant },
      },
      ui.text(item[3], { size = 12, weight = on and "bold" or "medium", color = on and style.on_surface or style.on_variant }),
    }
  end
  return Row { id = t.id, self = "stretch", background = t.background or style.container, items }
end

-- Numbers that roll: text drawn a character to a slot, each slot clipped,
-- so a character that changes slides out and its successor slides in (a
-- clock's minutes, a level). Slots are counted from the right, so 9 to 10
-- keeps the units in place. A number rolls up as it grows and down as it
-- shrinks; direction = 1 (up) or -1 sets it. Takes a Text's properties
-- (font, size, weight, stretch, round, color) and an id, which it needs to
-- tell one roll from another.
local rolled = {} -- The last text of each roll, by id, for its direction.
function ui.roll(t)
  local text = tostring(t[1] or t.text or "")
  local id = t.id or "roll"
  local direction = t.direction
  if not direction then
    local before, now = tonumber((rolled[id] or ""):match("%-?[%d%.]+")), tonumber(text:match("%-?[%d%.]+"))
    direction = (before and now and now < before) and -1 or 1
  end
  rolled[id] = text
  local size = t.size or 14
  if not style.animation.rolling then -- [animation] rolling = false: plain text.
    return Text { text, id = id, font = t.font or style.font, size = size, weight = t.weight, stretch = t.stretch,
                  round = t.round, color = t.color or ui.colors().content, self = t.self }
  end
  local travel = math.ceil(size * 1.1) * direction
  local still = style.reduced_motion
  local slots, count = {}, utf8.len(text) or #text
  local i = 0
  for _, code in utf8.codes(text) do
    i = i + 1
    local char = utf8.char(code)
    local slot = id .. ":" .. (count - i) -- From the right.
    slots[#slots + 1] = Box {
      id = slot, clip = true, animate = { width = style.quick },
      Text {
        char, id = slot .. ":" .. char,
        font = t.font or style.font, size = size, weight = t.weight, stretch = t.stretch, round = t.round,
        -- The slot's clip hides it outside: the old and the new move as one
        -- strip, no fading, so there's never an empty slot.
        color = t.color or ui.colors().content, animate = { translate_y = style.quick, opacity = ease(0.16), color = style.soft },
        enter = still and { opacity = 0 } or { translate_y = travel },
        exit = still and { opacity = 0 } or { translate_y = -travel },
      },
    }
  end
  return Row { id = id, align = "center", self = t.self, slots }
end

-- Text that cross-fades when it changes (a track's title): the old fades out
-- where it was as the new one fades in over it, rising a little, and the
-- width eases between them. Takes ui.text's options, and an id it needs; raw
-- = true makes a plain Text of the options (a numeric weight, a font of
-- one's own) in place of ui.text.
function ui.fade_text(text, options)
  options = options or {}
  local id = options.id or "fade"
  local props = {}
  for k, v in pairs(options) do if k ~= "id" and k ~= "raw" and k ~= "grow" then props[k] = v end end
  props.id = id .. ":" .. tostring(text)
  props.enter = style.reduced_motion and { opacity = 0 } or { opacity = 0, translate_y = 6 }
  props.exit = { opacity = 0 }
  props.animate = { opacity = ease(0.22), translate_y = style.quick, color = style.soft }
  local inner
  if options.raw then
    props[1] = text
    inner = Text(props)
  else
    inner = ui.text(text, props)
  end
  -- Wrapped, it takes the width it's in and doesn't animate it: wrapped
  -- text measures as wide as it's given, so a sliding width would narrow
  -- it, and it the width, a frame at a time (subtitles shrank to a word).
  if options.wrap then
    return Box { id = id, grow = options.grow, self = "stretch", clip = true, inner }
  end
  -- Clipped: the old one, longer, mustn't spill past the new width while it fades.
  return Box { id = id, grow = options.grow, clip = true, animate = { width = style.slide }, inner }
end

-- Material's container transform: a panel that grows out of what opened it
-- and shrinks back into it. The opener sends ui.from(id) with its message
-- (where that widget is, in the area the bars leave, as six numbers); the
-- panel reads them back with ui.origin(...) and makes its card's enter and
-- exit with ui.grow_from(origin, at, leaving), at saying where the card's
-- corner sits in that area: { right = 6, top = 6 } or { right = 6, bottom = 6 }
-- (and origin_x, origin_y on the card that corner). The card animates width,
-- height, radius, translate_x and translate_y; its content keeps its own
-- width and fades, so it doesn't reflow as the card grows. nil when there's
-- no origin: the panel's own enter then.
function ui.from(id)
  local b = callia.bounds(id)
  if not b then return end
  local a = b.area
  return b.x - a.x, b.y - a.y, b.width, b.height,
         a.x + a.width - (b.x + b.width), a.y + a.height - (b.y + b.height)
end

function ui.origin(x, y, w, h, right, bottom)
  if not (x and tonumber(x)) then return nil end
  return { x = tonumber(x), y = tonumber(y), width = tonumber(w), height = tonumber(h),
           right = tonumber(right), bottom = tonumber(bottom) }
end

function ui.grow_from(o, at, leaving)
  if not style.animation.opening then return { opacity = 0 } end
  if not o then return nil end
  return {
    width = o.width, height = o.height, radius = o.height / 2, opacity = leaving and 0 or nil,
    translate_x = at.left and (o.x - at.left) or (at.right - o.right),
    translate_y = at.bottom and (at.bottom - o.bottom) or (o.y - (at.top or 0)),
  }
end

-- The motion a surface opens and closes with, one of a few kinds, so every
-- surface of a kind moves the same way (1.6.2). ui.motion(kind, options,
-- props) fills props (a card's table) with enter, exit, animate, origin_x and
-- origin_y, keeping what props sets itself (its own animate entries are
-- added to the kind's). An option can be a function, read when it opens.
--   "panel": dropped from the bar; grows out of what opened it and shrinks
--     back into it (ui.grow_from). origin: the opener's place (ui.origin's,
--     nil for none: then it grows out of the bar's corner); bottom: true when
--     the bar is at the bottom; side: "right" (default) or "left"; inset: the
--     card's gap from the corner (6). corner: a function giving where the
--     card's corner is ({ left = 120, top = 6 }), for a card placed under
--     its opener (barlayout.panel's place.corner); side and inset then
--     aren't used.
--   "modal": in the middle of the screen (the launcher, the switcher, a
--     dialog); scales and fades in place. rise: how far it moves up as it
--     comes (0; negative for down).
--   "transient": comes in from an edge and goes back out (cards, the OSD).
--     edge: "right" (default), "left", "top" or "bottom"; distance (90).
--   ui.menu and tooltips are the fourth kind, built in.
local function read(v) if type(v) == "function" then return v() end return v end
local motions = {}
function motions.panel(o)
  local inset = o.inset or 6
  local function at()
    if o.corner then return o.corner() end
    local bottom = read(o.bottom)
    local corner = { bottom = bottom and inset or nil, top = not bottom and inset or nil }
    if o.side == "left" then corner.left = inset else corner.right = inset end
    return corner
  end
  local function fallback(leaving)
    local bottom = read(o.bottom)
    local reach = leaving and 10 or 14
    return { opacity = 0, scale = leaving and 0.92 or 0.88, translate_y = bottom and reach or -reach }
  end
  return {
    origin_x = function()
      if o.corner then return o.corner().left and 0 or 1 end
      return o.side == "left" and 0 or 1
    end,
    origin_y = function() return read(o.bottom) and 1 or 0 end,
    enter = function() return ui.grow_from(read(o.origin), at()) or fallback(false) end,
    exit = function() return ui.grow_from(read(o.origin), at(), true) or fallback(true) end,
    -- Going out it fades late, gone by the time it's small; coming in from
    -- something it's opaque from the start.
    animate = { opacity = style.fade_late, scale = style.slide, translate_x = style.slide, translate_y = style.slide,
                width = style.slide, height = style.slide, radius = style.slide },
  }
end
function motions.modal(o)
  local rise = o.rise or 0
  return {
    origin_x = 0.5, origin_y = 0.5,
    enter = function() return { opacity = 0, scale = 0.92, translate_y = read(rise) } end,
    exit = function() return { opacity = 0, scale = 0.95, translate_y = read(rise) * 0.6 } end,
    animate = { opacity = style.fade, scale = style.slide, translate_y = style.slide, height = style.slide },
  }
end
function motions.transient(o)
  local function away(leaving)
    local edge, distance = read(o.edge) or "right", o.distance or 90
    local t = { opacity = 0, scale = 0.94 }
    if edge == "right" or edge == "left" then t.translate_x = edge == "right" and distance or -distance
    else t.translate_y = edge == "bottom" and distance or -distance end
    if leaving then t.scale = 0.96 end
    return t
  end
  return {
    enter = function() return away(false) end,
    exit = function() return away(true) end,
    animate = { opacity = style.fade, scale = style.slide, translate_x = style.slide, translate_y = style.slide },
  }
end
function ui.motion(kind, options, props)
  props = props or {}
  local m = assert(motions[kind], "ui.motion: no kind " .. tostring(kind))(options or {})
  for key, value in pairs(m) do
    if key == "animate" then
      local merged = {}
      for k, v in pairs(value) do merged[k] = v end
      for k, v in pairs(props.animate or {}) do merged[k] = v end
      props.animate = merged
    elseif props[key] == nil then
      props[key] = value
    end
  end
  if not style.animation.opening and kind == "panel" then
    props.enter, props.exit = { opacity = 0 }, { opacity = 0 }
  end
  return props
end

-- One surface open at a time (1.6.2): a panel or a modal surface calls
-- ui.only(its name) as it opens, and the others close, each back into where
-- it came from. The polkit dialog and the switcher aren't among them: a
-- password prompt stays, and the switcher lives only while its key is held.
local closable = { "dashboard", "mixer", "bluetooth", "wifi", "history", "calendar", "launcher", "clipboard", "wallpapers", "editor" }
function ui.only(name)
  for _, other in ipairs(closable) do
    if other ~= name then callia.send(other, "hide") end
  end
end

-- A side sheet: a panel along the side (right, or left) of a full-screen
-- Layer, over a scrim, sliding in and out. Put it in the Layer's Box while
-- it's open; on_close from the scrim, the close button and Escape (give the
-- Layer on_key = ui.keys { Escape = close }). title, and the children.
function ui.sheet(t)
  local right = t.side ~= "left"
  local width = t.width or 360
  local body = {
    width = width, self = "stretch", gap = 12, padding = { 16, 20, 20, 24 }, align = "stretch",
    background = style.container_low, shadow = style.shadow_high,
    radius = right and { style.round(28), 0, 0, style.round(28) } or { 0, style.round(28), style.round(28), 0 },
    enter = style.animation.opening and { translate_x = right and width or -width } or { opacity = 0 },
    exit = style.animation.opening and { translate_x = right and width or -width } or { opacity = 0 },
    animate = { translate_x = style.motion.default_spatial },
    on_click = function() end,
    Row { gap = 8, align = "center", height = 48,
      ui.text(t.title or "", { size = 22, weight = "regular", grow = 1 }),
      t.on_close and ui.icon_button { "close", on_click = t.on_close } or false },
  }
  for i = 1, maxn(t) do
    if t[i] then body[#body + 1] = t[i] end
  end
  -- The scrim only dims; the row over it takes a click beside the sheet.
  return Box {
    id = t.id, self = "stretch", grow = 1,
    ui.scrim(),
    Row {
      self = "stretch", justify = right and "end" or "start",
      on_click = t.on_close or function() end,
      Column(body),
    },
  }
end

-- Shortcuts, as an on_key handler: on_key = ui.keys { ["ctrl+s"] = save }.
-- A name is the key's (as on_key gets it) after any of ctrl+, shift+,
-- alt+ and super+, in any order and case; letters match either case. The
-- modifiers must be exactly those. A function that returns false lets the
-- key go on.
function ui.keys(map)
  local wanted = {}
  for name, action in pairs(map) do
    local mods, key = { ctrl = false, shift = false, alt = false, super = false }, name
    while true do
      local mod, rest = key:match("^(%a+)%+(.+)$")
      if not mod or mods[mod:lower()] == nil then break end
      mods[mod:lower()], key = true, rest
    end
    local id = (mods.ctrl and "c" or "") .. (mods.shift and "s" or "") .. (mods.alt and "a" or "")
      .. (mods.super and "w" or "") .. "+" .. (#key == 1 and key:lower() or key)
    wanted[id] = action
  end
  return function(key, mods)
    local id = (mods.ctrl and "c" or "") .. (mods.shift and "s" or "") .. (mods.alt and "a" or "")
      .. (mods.super and "w" or "") .. "+" .. (#key == 1 and key:lower() or key)
    local action = wanted[id]
    if not action then return false end
    return action(key, mods) ~= false
  end
end

return ui
