-- Shared widgets in the shared look: local ui = require "ui".
--
--   ui.text(text, { size, color, weight, ... })     a label in style.font
--   ui.button { "Save", kind, icon, on_click, id }   kind: filled, tonal (default), danger, text
--   ui.icon_button { icon, on_click, selected, id, size }
--   ui.switch { on, on_change, id }                  on_change(new_value)
--   ui.slider { value, on_change, width, step, id }  value 0 to 1; dragged or scrolled
--   ui.segmented { options, value, on_change, id }   options: { { value, "Label" }, ... }
--   ui.field { value, placeholder, on_submit, on_change, width, focus, id }   a one-line text field
--   ui.row { title, subtitle, leading, trailing, on_click, id }
--   ui.section { "Title", ...rows }                  a heading over a card of rows
--   ui.nav { icon, "Label", selected, on_click, id } a sidebar's entry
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
-- Everything follows `style`, so callia.conf's [style] changes it too. Put a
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

local function merge(t, extra)
  for k, v in pairs(extra or {}) do t[k] = v end
  return t
end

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

function ui.button(t)
  local kind = style.button(t.kind or "tonal")
  local height = t.height or 36
  return Row {
    id = t.id, height = height, padding = { 0, t.icon and 14 or 18, 0, t.icon and 12 or 18 }, gap = 6,
    radius = style.round(height / 2), justify = "center", grow = t.grow, self = t.self,
    background = kind.background, cursor = "pointer",
    hovered = { background = kind.hovered }, pressed = { scale = 0.96 },
    animate = { background = style.soft, scale = style.quick },
    on_click = t.on_click,
    t.icon and Icon { t.icon, size = 16, weight = 600, color = kind.text } or nil,
    ui.text(t[1], { size = 13, color = kind.text, weight = "semibold" }),
  }
end

function ui.icon_button(t)
  local size = t.size or 36
  local on = t.selected
  return Box {
    id = t.id, width = size, height = size, radius = style.round(size / 2), cursor = "pointer",
    -- Round when off, a rounded square when on: Material 3 Expressive's toggle.
    shape = t.selected ~= nil and (on and "square" or "circle") or nil,
    background = on and style.primary or style.clear,
    hovered = { background = on and callia.mix(style.primary, style.on_surface, 0.12) or callia.alpha(style.on_surface, 0.08) },
    pressed = { scale = 0.92 },
    animate = { background = style.soft, scale = style.quick, shape = style.morph },
    on_click = t.on_click,
    Icon { t[1], size = math.floor(size * 0.5), fill = on and 1 or 0, animate = { fill = style.soft },
           color = on and style.on_primary or style.on_surface },
  }
end

-- Material 3's switch: the track fills with the accent and the thumb grows.
function ui.switch(t)
  local on = t.on
  return Box {
    id = t.id, width = 52, height = 32, radius = style.round(16), cursor = "pointer",
    background = on and style.primary or style.container_high,
    border = on and 0 or 2, border_color = callia.alpha(style.on_surface, 0.3),
    animate = { background = style.soft },
    on_click = function() if t.on_change then t.on_change(not on) end end,
    Box {
      width = on and 24 or 16, height = on and 24 or 16, radius = style.round(12),
      background = on and style.on_primary or style.on_variant,
      translate_x = on and 10 or -10,
      animate = { translate_x = style.quick, width = style.quick, height = style.quick, background = style.soft },
    },
  }
end

function ui.slider(t)
  local width = t.width or 220
  local step = t.step or 0.01
  local value = math.max(0, math.min(1, t.value or 0))
  local function set(v)
    v = math.floor(math.max(0, math.min(1, v)) / step + 0.5) * step
    if t.on_change and v ~= value then t.on_change(v) end
  end
  return Box {
    id = t.id, width = width, height = 24, cursor = "pointer", radius = style.round(12), -- For Tab's ring.
    on_drag = function(x) set(x) end,
    on_scroll = function(down) set(value - down * step * 5) end,
    -- Tab stops at it (it has on_drag): Left and Right move it a twentieth, Home and End to the ends.
    on_key = function(key)
      local to = key == "Left" and value - 0.05 or key == "Right" and value + 0.05
                 or key == "Home" and 0 or key == "End" and 1
      if not to then return false end
      set(to)
      return true
    end,
    Box {
      width = width, height = 6, radius = style.round(3), background = style.container_high, align = "start",
      Box { width = math.max(6, width * value), height = 6, radius = style.round(3), background = style.primary,
            animate = { width = style.quick } },
    },
    Box {
      width = 18, height = 18, radius = style.round(9), background = style.primary,
      border = 3, border_color = style.surface,
      translate_x = width * value - width / 2,
      hovered = { scale = 1.15 },
      animate = { translate_x = style.quick, scale = style.quick },
    },
  }
end

-- A row of choices, one of them selected.
function ui.segmented(t)
  local items = {}
  local function id_of(option) return (t.id or "segmented") .. ":" .. tostring(option[1]) end
  for i, option in ipairs(t.options) do
    local chosen = option[1] == t.value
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
      height = 32, padding = { 0, 14 }, radius = style.round(16), cursor = "pointer",
      background = chosen and style.primary or style.clear,
      hovered = not chosen and { background = callia.alpha(style.on_surface, 0.08) } or nil,
      animate = { background = style.soft },
      on_click = function() if t.on_change and not chosen then t.on_change(option[1]) end end,
      ui.text(option[2], { size = 13, weight = "semibold", color = chosen and style.on_primary or style.on_surface }),
    }
  end
  return Row { id = t.id, padding = 4, gap = 2, radius = style.round(20), background = style.container_high, items }
end

-- A one-line text field: on_submit(text) on Enter, on_change(text) at
-- every edit.
function ui.field(t)
  return Row {
    id = t.id, width = t.width or 240, height = 36, padding = { 0, 14 }, radius = style.round(12),
    background = style.container_high, cursor = "text",
    border = 1, border_color = style.outline,
    Input {
      id = (t.id or "field") .. ":input", grow = 1,
      value = t.value, placeholder = t.placeholder,
      font = style.font, size = 13, color = style.on_surface, placeholder_color = style.on_variant,
      on_submit = t.on_submit, on_change = t.on_change, focus = t.focus,
    },
  }
end

-- A list row: an icon, a title over a subtitle, and something at the end.
function ui.row(t)
  local leading = t.leading
  if type(leading) == "string" then
    leading = Box {
      width = 36, height = 36, radius = style.round(12), background = callia.alpha(style.primary, 0.14),
      Icon { leading, size = 18, color = style.primary },
    }
  end
  return Row {
    id = t.id, padding = { 10, 16 }, gap = 14, radius = style.round(16),
    cursor = t.on_click and "pointer" or nil,
    hovered = t.on_click and { background = callia.alpha(style.on_surface, 0.05) } or nil,
    animate = { background = style.soft },
    on_click = t.on_click,
    leading,
    Column {
      grow = 1, gap = 2, align = "start",
      ui.text(t.title, { size = 14, weight = "semibold" }),
      -- subtitle_width: a long subtitle wraps at that width.
      t.subtitle and ui.text(t.subtitle, { size = 12, color = style.on_variant, wrap = t.subtitle_width and true or nil,
                                           max_width = t.subtitle_width }) or nil,
    },
    t.trailing,
  }
end

-- A sidebar's entry: Material 3's navigation drawer item.
function ui.nav(t)
  local on = t.selected
  return Row {
    id = t.id, height = 44, padding = { 0, 16 }, gap = 12, radius = style.round(22), cursor = "pointer",
    background = on and callia.alpha(style.primary, 0.18) or style.clear,
    hovered = not on and { background = callia.alpha(style.on_surface, 0.06) } or nil,
    pressed = { scale = 0.97 },
    animate = { background = style.soft, scale = style.quick },
    on_click = t.on_click,
    Icon { t[1], size = 18, fill = on and 1 or 0, animate = { fill = style.soft },
           color = on and style.primary or style.on_variant },
    ui.text(t[2], { size = 14, weight = "semibold", color = on and style.on_surface or style.on_variant }),
  }
end

-- A heading over a card holding rows.
-- The rows can be functions (bindings), as anywhere else.
function ui.section(t)
  local card = { gap = 2, padding = 6, radius = style.round(22), background = style.container, align = "stretch" }
  for i = 2, #t do card[#card + 1] = t[i] end
  return Column {
    id = t.id, gap = 8, align = "stretch",
    Row { padding = { 0, 6 }, ui.text(t[1], { size = 13, weight = "semibold", color = style.primary }) },
    Column(card),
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
