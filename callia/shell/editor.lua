-- The desktop's editor (1.7): Super + Shift + E, `callia msg editor
-- toggle` (or `desktop edit`), the dashboard's widgets button, or Edit
-- desktop in the desktop's menu. The desktop shrinks into a card in the
-- middle, the wallpaper blurred around it, a toolbar over it:
--
--   the screen it's on   Widgets  Wallpaper  Style   (Bar, Dock: to come)
--   the grid  undo  redo   Done
--
-- In the card the widgets are themselves, at their size, only scaled: drag
-- one to move it, its corner to resize it to the sizes it comes in, its ⋯
-- (or a click) for its options. A tab opens its panel at the right and the
-- card makes room. Undo and redo (Ctrl+Z, Ctrl+Shift+Z) take back the
-- layout, the wallpaper and the style alike, back to when it opened.
-- Escape lets go of the chosen widget, then closes the panel, then the
-- editor; Delete removes the chosen one.

local ui = require "ui"
local conf = require "conf"
local widgets = require "widgets"
local layout = require "layout"
local wallshow = require "wallshow"
local transitions = require "transitions"
local presets = require "presets"

-- Kept when the components run again, as a new wallpaper's colours or a
-- style change make them do, so the editor stays as it was.
local open = callia.keep("open", false)
-- "opening" while the desktop shrinks into the card, "open", then
-- "closing" while it grows back over the desktop's own widgets; the
-- surface goes only once it's exactly over them, so nothing jumps.
local phase = callia.keep("phase", "open")
local timer
local tab = callia.keep("tab", nil)           -- "widgets", "wallpaper", "style", or nil.
local selected = callia.keep("selected", nil) -- "output\tid"
local drag = state(nil)                       -- The widget being moved or resized.
local show_grid = callia.keep("grid", true)
local kept_history = callia.keep("history", "")
local live = state({})                        -- A style slider's value while it's dragged.

-- Undo's steps, kept as Lua source in a string.
local function serialize(v)
  if type(v) == "table" then
    local out = {}
    for k, x in pairs(v) do out[#out + 1] = "[" .. serialize(k) .. "]=" .. serialize(x) end
    return "{" .. table.concat(out, ",") .. "}"
  end
  return string.format("%q", v)
end
local function deserialize(text)
  local f = text ~= "" and load("return " .. text, "history", "t", {})
  local ok, v = pcall(f or function() end)
  return ok and type(v) == "table" and v or { back = {}, forward = {} }
end
local history = state(deserialize(kept_history.value))
callia.on_change(function() return history.value end, function(h) kept_history.value = serialize(h) end)

-- Run again in the middle of opening or closing: where it was going.
if phase.value == "closing" then open.value = false end
phase.value = "open"

local TOP = 84       -- The toolbar's band.
local MARGIN = 28
local PANEL = 360
local HANDLE = 26    -- A handle's side as it looks, whatever the card's scale.

local tabs = { widgets = true, wallpaper = true, style = true }

-- Undo: the layout, the wallpaper and the style keys the editor changes,
-- as they were before each change. Changes to one thing in quick
-- succession (a slider dragged) are one step.

-- A step is a look, as a preset keeps one (lib/presets.lua).
local snapshot, restore = presets.snapshot, presets.restore

local last_what, last_at = nil, 0
local function record(what)
  local now = os.time()
  local h = history.value
  if what == last_what and now - last_at <= 2 then
    last_at = now
    return
  end
  last_what, last_at = what, now
  local back = { table.unpack(h.back) }
  back[#back + 1] = snapshot()
  if #back > 50 then table.remove(back, 1) end
  history.value = { back = back, forward = {} }
end

local function step(from, to)
  local h = history.value
  local list = h[from]
  if #list == 0 then return end
  local a, b = { table.unpack(h[from]) }, { table.unpack(h[to]) }
  local s = table.remove(a)
  b[#b + 1] = snapshot()
  last_what = nil
  history.value = { [from] = a, [to] = b }
  restore(s)
end
local function undo() step("back", "forward") end
local function redo() step("forward", "back") end

local function edit_layout(f) record("layout") f() end
local function set_style(key, value)
  record("style:" .. key)
  conf.set(conf.path, "style", key, value)
end
local function set_wallpaper(path, mode)
  record("wallpaper")
  wallpaper.set(path, mode)
end

-- Opening and closing

local function later(seconds, f)
  if timer then timer:stop() end
  timer = callia.after(seconds, function() timer = nil f() end)
end

local function show(which)
  if not open.value then
    history.value = { back = {}, forward = {} }
    last_what = nil
    phase.value = "opening"
    later(0.35, function() phase.value = "open" end)
  elseif phase.value == "closing" then
    phase.value = "open"
    if timer then timer:stop() timer = nil end
  end
  if tabs[which] then tab.value = which end
  open.value = true
end

local function close()
  if not open.value or phase.value == "closing" then return end
  selected.value, drag.value, tab.value = nil, nil, nil
  phase.value = "closing"
  -- It stays "closing" (the card where the desktop is) while the surface
  -- goes; the next show starts it over.
  later(0.5, function() open.value = false end)
end

callia.on_message(function(what, which)
  if what == "toggle" then
    if open.value and phase.value ~= "closing" then close() else show(which) end
  elseif what == "show" then show(which)
  elseif what == "hide" then close() end
end)

callia.on_change(function() return open.value end, function(on)
  if on then ui.only("editor") end
  layout.uses(on) -- The widgets in the card are this component's own.
end)
if open.value then layout.uses(true) end

local function chosen_id(output)
  local s = selected.value
  if not s then return nil end
  local o, id = s:match("^(.-)\t(.*)$")
  return o == output and id or nil
end

-- Where a drag would put its widget: { col, row, w, h, ok }.
local function target(g, items, d)
  local item
  for _, i in ipairs(items) do if i.id == d.id then item = i end end
  if not item then return nil end
  local t = { id = item.id, col = item.col, row = item.row, w = item.w, h = item.h }
  local x, y, w, h = layout.rect(g, item)
  if d.mode == "move" then
    t.col = math.max(1, math.min(g.cols - item.w + 1, math.floor((x + d.px - d.sx) / g.cw + 0.5) + 1))
    t.row = math.max(1, math.min(g.rows - item.h + 1, math.floor((y + d.py - d.sy) / g.ch + 0.5) + 1))
  else
    local want_w = (w + d.px - d.sx + 2 * layout.GAP) / g.cw
    local want_h = (h + d.py - d.sy + 2 * layout.GAP) / g.ch
    local best, distance
    for _, size in ipairs(widgets.kinds[item.kind].sizes) do
      local sw, sh = layout.size_of(size)
      local dd = (sw - want_w) ^ 2 + (sh - want_h) ^ 2
      if not distance or dd < distance then best, distance = { sw, sh }, dd end
    end
    t.w, t.h = best[1], best[2]
  end
  t.ok = layout.fits(g, items, t)
  return t
end

-- The card: the desktop as it is, scaled

local function cells(g)
  local rows = { id = "grid", self = "stretch", gap = 0, enter = { opacity = 0 }, exit = { opacity = 0 },
                 animate = { opacity = style.fade } }
  for _ = 1, g.rows do
    local row = { gap = 0, height = g.ch, self = "stretch" }
    for _ = 1, g.cols do
      row[#row + 1] = Box { width = 0, grow = 1, height = g.ch, padding = layout.GAP,
                            Box { self = "stretch", radius = style.round(22),
                                  background = callia.alpha(style.on_surface, 0.06) } }
    end
    rows[#rows + 1] = Row(row)
  end
  return Column(rows)
end

local function handle(icon, at, size, color, on)
  return Box {
    self = at, width = size, height = size, radius = style.round(size / 2), justify = "center", align = "center",
    background = color, translate_x = at == "end" and -size * 0.3 or 0, translate_y = -size * 0.3,
    enter = { opacity = 0, scale = 0.5 }, animate = { opacity = style.fade, scale = style.quick },
    Icon { icon, size = math.floor(size * 0.55), color = on },
  }
end

local function piece(g, item, s, d, t, chosen, plain)
  local x, y, w, h = layout.rect(g, item)
  local moving = d and d.id == item.id
  if moving and d.mode == "move" then
    x, y = x + d.px - d.sx, y + d.py - d.sy
  elseif moving and t then
    w, h = t.w * g.cw - 2 * layout.GAP, t.h * g.ch - 2 * layout.GAP
  end
  -- The handles sit on the card's corners, outside it, centred on them.
  local size = math.floor(HANDLE / s)
  local function handle(id, icon, hx, hy, background, color)
    return Box {
      id = id, self = "start", width = size, height = size, translate_x = hx - size / 2, translate_y = hy - size / 2,
      radius = style.round(size / 2), justify = "center", align = "center", background = background,
      border = math.ceil(1.5 / s), border_color = callia.alpha(style.surface, 0.9),
      shadow = style.shadow, scale = moving and 1.15 or 1,
      enter = { opacity = 0, scale = 0.4 }, exit = { opacity = 0, scale = 0.4 },
      animate = { opacity = style.fade, scale = style.quick, translate_x = style.slide, translate_y = style.slide },
      Icon { icon, size = math.floor(size * 0.58), color = color },
    }
  end
  return Box {
    id = "slot:" .. item.id, self = "stretch", padding = { y, 0, 0, x },
    layout.card { g = g, item = item, w = w, h = h, framed = not plain, border = chosen or moving,
                  lifted = moving and d.mode == "move", cells = moving and t and d.mode == "resize" and t or nil,
                  still = phase.value ~= "open" },
    not plain and handle("more:" .. item.id, "more_horiz", w - 4, 4, style.surface, style.on_surface) or false,
    not plain and handle("size:" .. item.id, "south_east", w - 4, h - 4, style.primary, style.on_primary) or false,
  }
end

local function card(g, output, geometry)
  local items = layout.on_output(layout.items(), output)
  local d = drag.value
  d = d and d.output == output and d or nil
  local t = d and target(g, items, d)
  local s = geometry.s
  local chosen = chosen_id(output)
  -- Plain as it closes: as the desktop draws them, no handles, no grid.
  local plain = phase.value == "closing"
  local layers = {
    id = "card", self = "start", width = g.W, height = g.H, radius = plain and 0 or style.round(30) / s, clip = true,
    background = wallpaper.background,
    scale = s, translate_x = geometry.tx, translate_y = geometry.ty,
    shadow = not plain and { y = 12 / s, blur = 48 / s, color = callia.alpha(style.scrim, 0.4) } or nil,
    -- From where the desktop's area is, at its size.
    enter = { scale = 1, translate_x = geometry.x0, translate_y = geometry.y0, radius = 0 },
    animate = { scale = style.slide, translate_x = style.slide, translate_y = style.slide, radius = style.slide },
    function() return wallshow.layers { fit = "screen" } end,
    show_grid.value and phase.value == "open" and cells(g) or false,
  }
  if t then
    local x, y, w, h = layout.rect(g, t)
    layers[#layers + 1] = Box { id = "landing-slot", self = "stretch", padding = { y, 0, 0, x },
      Box { id = "landing", self = "start", width = w, height = h, radius = style.round(26),
            border = math.ceil(2 / s), border_color = t.ok and style.primary or style.danger,
            background = callia.alpha(t.ok and style.primary or style.danger, 0.14),
            animate = { width = style.quick, height = style.quick } } }
  end
  -- Handles, the grid and the frameless ones' cards come once it has opened.
  local quiet = phase.value ~= "open"
  for _, item in ipairs(items) do
    if not (d and d.id == item.id) then layers[#layers + 1] = piece(g, item, s, d, t, chosen == item.id, quiet) end
  end
  for _, item in ipairs(items) do -- The one dragged, over the others.
    if d and d.id == item.id then layers[#layers + 1] = piece(g, item, s, d, t, true) end
  end
  -- Over it all, what takes the presses: the widgets are only looked at
  -- here, their own buttons left alone. A press on a widget's corner
  -- resizes it, on its ⋯ opens its options, elsewhere on it moves it; a
  -- click without a move chooses it.
  local size = HANDLE / s
  layers[#layers + 1] = not plain and Box {
    id = "grab", self = "stretch", cursor = d and "grab" or "default",
    on_drag = function(fx, fy, phase)
      local px, py = fx * g.W, fy * g.H
      if phase == "start" then
        -- The handles first: they reach past the widget's edge.
        local hit, corner, dots
        local reach = size * 0.75
        for _, item in ipairs(items) do
          local x, y, w, h = layout.rect(g, item)
          local near = function(hx, hy) return math.abs(px - hx) <= reach and math.abs(py - hy) <= reach end
          local this = { item = item, x = x, y = y, w = w, h = h }
          if near(x + w - 4, y + h - 4) then hit, corner, dots = this, true, false
          elseif near(x + w - 4, y + 4) then hit, corner, dots = this, false, true end
        end
        if not hit then
          for _, item in ipairs(items) do
            local x, y, w, h = layout.rect(g, item)
            if px >= x and px <= x + w and py >= y and py <= y + h then hit = { item = item, x = x, y = y, w = w, h = h } end
          end
        end
        if not hit then
          selected.value = nil
          return
        end
        drag.value = { output = output, id = hit.item.id, mode = corner and "resize" or "move", dots = dots,
                       sx = px, sy = py, px = px, py = py, moved = false }
      elseif drag.value then
        local now = drag.value
        local moved = now.moved or math.abs(px - now.sx) + math.abs(py - now.sy) > 6 / s
        local next = { output = now.output, id = now.id, mode = now.mode, dots = now.dots, sx = now.sx, sy = now.sy,
                       px = px, py = py, moved = moved }
        if phase == "end" then
          drag.value = nil
          selected.value = output .. "\t" .. now.id
          if moved then
            local land = target(g, items, next)
            if land and land.ok then
              edit_layout(function()
                layout.update(output, now.id, function(i) i.col, i.row, i.w, i.h = land.col, land.row, land.w, land.h end)
              end)
            end
          elseif now.dots or not tab.value then
            tab.value = "widgets"
          end
        else
          drag.value = next
        end
      end
    end,
  } or nil
  return Box(layers)
end

-- The toolbar

local function divider()
  return Box { width = 13, height = 24, justify = "center", Box { width = 1, height = 24, background = style.outline } }
end

local function tab_button(name, icon, label)
  local on = tab.value == name
  return Row {
    id = "tab:" .. name, height = 40, gap = 8, padding = { 0, 14, 0, 12 }, align = "center", cursor = "pointer",
    radius = style.round(20), background = on and style.secondary_container or style.clear,
    hovered = { background = style.hover(on and style.secondary_container or style.container, style.on_surface) },
    pressed = { scale = 0.95 },
    animate = { background = style.soft, scale = style.quick },
    on_click = function() tab.value = not on and name or nil end,
    Icon { icon, size = 20, fill = on and 1 or 0, animate = { fill = style.soft },
           color = on and style.on_secondary_container or style.on_variant },
    ui.text(label, { size = 14, weight = on and "semibold" or "medium",
                     color = on and style.on_secondary_container or style.on_surface }),
  }
end

-- A tab that leaves the editor for somewhere else: the bar's own edit mode,
-- Settings.
local function link_tab(name, icon, label, go)
  return Row {
    id = "tab:" .. name, height = 40, gap = 8, padding = { 0, 14, 0, 12 }, align = "center",
    radius = style.round(20), cursor = "pointer", background = style.clear,
    hovered = { background = style.hover(style.container, style.on_surface) },
    pressed = { scale = 0.96 }, animate = { background = style.soft, scale = style.quick },
    on_click = go,
    Icon { icon, size = 20, color = style.on_variant },
    ui.text(label, { size = 14, weight = "medium" }),
  }
end

local function small_button(icon, id, on_click, enabled, selected_now)
  return Box {
    id = id, width = 40, height = 40, radius = style.round(20), justify = "center", align = "center",
    cursor = enabled and "pointer" or nil, opacity = enabled and 1 or 0.38,
    background = selected_now and style.secondary_container or style.clear,
    hovered = enabled and { background = style.hover(selected_now and style.secondary_container or style.container,
                                                     style.on_surface) } or nil,
    pressed = enabled and { scale = 0.9 } or nil,
    animate = { background = style.soft, scale = style.quick, opacity = style.soft },
    on_click = enabled and on_click or nil,
    Icon { icon, size = 20, fill = selected_now and 1 or 0,
           color = selected_now and style.on_secondary_container or style.on_variant },
  }
end

local function toolbar(output)
  local h = history.value
  return Row {
    id = "toolbar", height = 56, gap = 2, padding = { 0, 8 }, align = "center", radius = style.round(28),
    background = style.container, shadow = style.shadow_high, on_click = function() end,
    enter = { opacity = 0, translate_y = -24 }, exit = { opacity = 0, translate_y = -24 },
    animate = { opacity = style.fade, translate_y = style.slide },
    Box { width = 40, height = 40, radius = style.round(20), justify = "center", align = "center",
          background = style.primary, shape = "cookie9",
          Icon { "edit", size = 20, fill = 1, color = style.on_primary } },
    Row { height = 40, gap = 8, padding = { 0, 14, 0, 10 }, align = "center",
      Icon { "desktop_windows", size = 20, color = style.on_variant },
      ui.text(output ~= "" and output or "Desktop", { size = 14, weight = "medium" }) },
    divider(),
    tab_button("widgets", "widgets", "Widgets"),
    tab_button("wallpaper", "wallpaper", "Wallpaper"),
    tab_button("style", "palette", "Style"),
    link_tab("bar", "toolbar", "Bar", function() close() callia.send("bar", "edit") end),
    link_tab("dock", "dock_to_bottom", "Dock",
             function() close() apps.run("env CALLIA_SETTINGS_PAGE=bar callia app settings") end),
    divider(),
    ui.tooltip { "The grid", id = "tip:grid",
                 small_button(show_grid.value and "grid_on" or "grid_off", "grid",
                              function() show_grid.value = not show_grid.value end, true, show_grid.value) },
    ui.tooltip { "Undo (Ctrl+Z)", id = "tip:undo", small_button("undo", "undo", undo, #h.back > 0) },
    ui.tooltip { "Redo (Ctrl+Shift+Z)", id = "tip:redo", small_button("redo", "redo", redo, #h.forward > 0) },
    Box { width = 6 },
    ui.button { "Done", icon = "check", kind = "filled", on_click = close },
  }
end

-- The panels

-- A row whose control is too wide to sit beside its title: the title over it.
local function stacked(id, title, control)
  return Column {
    id = id, padding = { 12, 16 }, gap = 10, self = "stretch", align = "start",
    ui.text(title, { size = 15, weight = "medium", color = style.on_surface }),
    control,
  }
end

local function option_row(output, item, def)
  local value = widgets.value(def, item.options[def.key])
  local function set(v)
    edit_layout(function() layout.update(output, item.id, function(i) i.options[def.key] = tostring(v) end) end)
  end
  local control
  if def.kind == "switch" then
    control = ui.switch { id = "opt:" .. def.key, on = value, on_change = set }
  elseif def.kind == "choice" then
    return stacked("row:" .. def.key, def.title,
                   ui.segmented { id = "opt:" .. def.key, small = true, value = tostring(value), options = def.choices,
                                  on_change = set })
  else
    return stacked("row:" .. def.key, def.title,
                   ui.field { id = "opt:" .. def.key, width = PANEL - 2 * 18 - 2 * 16 - 16, value = tostring(value), on_submit = set })
  end
  return ui.row { id = "row:" .. def.key, title = def.title, trailing = control }
end

-- The kinds to add, each as it will look: the widget itself at its first
-- size, scaled down onto a bit of the wallpaper, its name and sizes under it.
local PREVIEW_W, PREVIEW_H = PANEL - 2 * 18 - 2 * 8, 128

local function preview(g, name)
  local k = widgets.kinds[name]
  local wc, hc = layout.size_of(k.sizes[1])
  local pw, ph = wc * g.cw - 2 * layout.GAP, hc * g.ch - 2 * layout.GAP
  local sc = math.min(1, (PREVIEW_W - 24) / pw, (PREVIEW_H - 24) / ph)
  local item = { output = "", id = "preview:" .. name, kind = name, col = 1, row = 1, w = wc, h = hc, options = {} }
  local soft = wallpaper.path and wallpaper.thumbnail(wallpaper.path)
  return Box {
    width = PREVIEW_W, height = PREVIEW_H, radius = style.round(18), clip = true, justify = "center", align = "center",
    background = style.container_high,
    soft and Image { soft, self = "stretch", fit = "cover", opacity = 0.9 } or false,
    Box { width = math.floor(pw * sc), height = math.floor(ph * sc),
      Box { self = "start", width = pw, height = ph, scale = sc, origin_x = 0, origin_y = 0,
            layout.card { g = g, item = item, w = pw, h = ph, still = true } } },
  }
end

local function add_list(g, output)
  local list = { gap = 10, align = "stretch" }
  -- How many of each are on this screen already: they can be added again,
  -- and say so.
  local placed = {}
  for _, item in ipairs(layout.on_output(layout.items(), output)) do placed[item.kind] = (placed[item.kind] or 0) + 1 end
  for _, name in ipairs(widgets.order) do
    local k = widgets.kinds[name]
    local here = placed[name] or 0
    local chips = { gap = 4 }
    for _, size in ipairs(k.sizes) do
      chips[#chips + 1] = Box { height = 22, padding = { 0, 8 }, radius = style.round(11), justify = "center",
                                align = "center", background = style.container_high,
                                ui.text((size:gsub("x", " × ")), { size = 11, weight = "medium", color = style.on_variant }) }
    end
    list[#list + 1] = Column {
      id = "add:" .. name, gap = 8, padding = 8, radius = style.round(24), cursor = "pointer", align = "start",
      background = style.container,
      hovered = { background = style.hover(style.container, style.on_surface) }, pressed = { scale = 0.97 },
      animate = { background = style.soft, scale = style.quick },
      on_click = function()
        local id
        edit_layout(function() id = layout.add(output, g, name) end)
        if id then selected.value = output .. "\t" .. id end
      end,
      preview(g, name),
      Row { gap = 8, align = "center", padding = { 0, 4, 2, 6 }, width = PREVIEW_W,
        Icon { k.icon, size = 18, color = style.primary },
        Column { grow = 1, gap = 0, align = "start",
          ui.text(k.title, { size = 14, weight = "semibold" }),
          here > 0 and ui.text(here == 1 and "On screen" or (here .. " on screen"),
                               { size = 11, color = style.on_variant }) or nil },
        Row(chips),
        Box { width = 28, height = 28, radius = style.round(14), justify = "center", align = "center",
              background = style.primary, Icon { "add", size = 18, color = style.on_primary } } },
    }
  end
  return Column(list)
end

local function widgets_panel(g, output)
  local items = layout.on_output(layout.items(), output)
  local id = chosen_id(output)
  local chosen
  for _, item in ipairs(items) do if item.id == id then chosen = item end end
  local list = { gap = 16, align = "stretch" }
  if chosen then
    local k = widgets.kinds[chosen.kind]
    local sizes = {}
    for _, sz in ipairs(k.sizes) do sizes[#sizes + 1] = { sz, (sz:gsub("x", " × ")) } end
    local about = { id = "about:" .. chosen.id, gap = 12, align = "stretch",
      enter = { opacity = 0, translate_y = -6 }, animate = { opacity = style.fade, translate_y = style.quick },
      Row { gap = 12, align = "center",
        Box { width = 44, height = 44, justify = "center", align = "center", shape = "cookie7",
              background = style.primary_container,
              Icon { k.icon, size = 22, color = style.on_primary_container } },
        Column { grow = 1, gap = 0,
          ui.text(k.title, { size = 17, weight = "bold" }),
          ui.text("Column " .. chosen.col .. ", row " .. chosen.row, { size = 12, color = style.on_variant }) },
        ui.icon_button { "delete", id = "remove", kind = "danger",
                         on_click = function()
                           edit_layout(function() layout.remove(output, chosen.id) end)
                           selected.value = nil
                         end } },
      ui.section { "Size",
        stacked("row:size", "Cells", ui.segmented {
          id = "opt:size", small = true, value = chosen.w .. "x" .. chosen.h, options = sizes,
          on_change = function(sz)
            local w, h = layout.size_of(sz)
            local t = { id = chosen.id, col = chosen.col, row = chosen.row, w = w, h = h }
            if layout.fits(g, items, t) then
              edit_layout(function() layout.update(output, chosen.id, function(i) i.w, i.h = w, h end) end)
            end
          end }) },
    }
    if #k.options > 0 then
      local opts = { "Options" }
      for _, def in ipairs(k.options) do opts[#opts + 1] = option_row(output, chosen, def) end
      about[#about + 1] = ui.section(opts)
    end
    list[#list + 1] = Column(about)
  end
  list[#list + 1] = Column { gap = 8, align = "stretch",
    ui.text("Add a widget", { size = 13, weight = "semibold", color = style.primary }),
    add_list(g, output) }
  return list
end

local MODES = { { "fill", "Fill" }, { "fit", "Fit" }, { "center", "Center" }, { "stretch", "Stretch" } }

local function wall_tile(w)
  local current = w.path == wallpaper.path
  local thumb = wallpaper.thumbnail(w.path)
  return Box {
    id = "wt:" .. w.path, width = 0, grow = 1, height = 96, radius = style.round(16), clip = true,
    cursor = "pointer", background = style.container,
    ring = current and 2.5 or 0,
    hovered = { scale = 1.02 }, pressed = { scale = 0.95 }, animate = { scale = style.quick, ring = style.soft },
    on_click = function() if not current then set_wallpaper(w.path, wallpaper.mode) end end,
    thumb and Image { thumb, self = "stretch", fit = "cover", enter = { opacity = 0 },
                      animate = { opacity = style.soft } } or false,
    current and Box { self = "end", width = 24, height = 24, radius = style.round(12), translate_x = -6,
                      translate_y = -6, background = style.primary, justify = "center", align = "center",
                      Icon { "check", size = 16, color = style.on_primary } } or false,
  }
end

local function wall_row(pair) -- At the top: the same function each build.
  return Row { gap = 8, height = 96, wall_tile(pair[1]), pair[2] and wall_tile(pair[2]) or Box { width = 0, grow = 1 } }
end

-- How the next wallpaper comes in: the family (any, the subject's, the
-- simple ones, sand), then a chip for each of the family's, in rows of three. A
-- chip picks that one; clicked again, it's back to any of the family.
local FAMILIES = { { "random", "Any" }, { "subject", "Subject" }, { "simple", "Simple" }, { "sand", "Sand" } }
local function transition_chips()
  local value = conf.get("wallpaper", "transition", "random")
  local family = transitions.family(value)
  local function set(v) conf.set(conf.path, "wallpaper", "transition", v) end
  local rows = { ui.segmented { id = "tr:family", value = family, options = FAMILIES, small = true, on_change = set } }
  local list = transitions[family] or {}
  for i = 1, #list, 3 do
    local row = { gap = 6 }
    for j = i, math.min(i + 2, #list) do
      local t = list[j]
      row[#row + 1] = ui.chip { id = "tr:" .. t[1], t[2], icon = value ~= t[1] and t[3] or nil,
                                selected = value == t[1],
                                on_click = function() set(value == t[1] and family or t[1]) end }
    end
    rows[#rows + 1] = Row(row)
  end
  return Column { gap = 6, table.unpack(rows) }
end

local function wallpaper_panel()
  local pairs_ = {}
  local list = wallpaper.list()
  for i = 1, #list, 2 do pairs_[#pairs_ + 1] = { list[i], list[i + 1], key = list[i].path } end
  local mode = wallpaper.mode
  return {
    Column { gap = 8, align = "stretch",
      ui.text("How it covers the screen", { size = 13, weight = "semibold", color = style.primary }),
      ui.segmented { id = "fit", value = mode, options = MODES, grow = 1,
        on_change = function(m) if wallpaper.path then set_wallpaper(wallpaper.path, m) end end } },
    Column { gap = 8, align = "stretch",
      ui.text("How the next one comes in", { size = 13, weight = "semibold", color = style.primary }),
      transition_chips() },
    Row { gap = 8, align = "center",
      ui.text(#list .. " wallpapers", { size = 13, weight = "semibold", color = style.primary, grow = 1 }),
      ui.button { "Browse", icon = "photo_library", size = "small",
                  on_click = function() close() callia.send("wallpapers", "show") end } },
    #list > 0 and Scroll { id = "walls", grow = 1, fade = style.edge_fade, height = 0, self = "stretch", gap = 8, items = pairs_, row = wall_row, row_height = 96,
                           key = function(p) return p.key end }
      or ui.text("No wallpapers in wall.conf's folders", { size = 13, color = style.on_variant }),
  }
end

local function percent(v) return math.floor(v * 100 + 0.5) .. "%" end

-- A style slider: written a moment after it stops moving, shown as it moves.
local pending = {}
local function style_slider(key, title, icon, low, high, describe)
  local value = live.value[key] or theme[key] or low
  local span = high - low
  return ui.row {
    id = "style:" .. key, title = title, leading = icon, subtitle = describe(value),
    trailing = ui.slider {
      id = "style:" .. key .. ":slider", width = 116, value = (value - low) / span,
      bubble = function(f) return percent(low + f * span) end,
      on_change = function(f)
        local v = low + f * span
        local copy = {}
        for k, x in pairs(live.value) do copy[k] = x end
        copy[key] = v
        live.value = copy
        if pending[key] then pending[key]:stop() end
        pending[key] = callia.after(0.25, function()
          pending[key] = nil
          set_style(key, string.format("%.2f", v))
        end)
      end,
    },
  }
end

-- Presets: each a tile on its wallpaper, its name over it; a click puts the
-- whole look back (one undo step), the × forgets it. Under them, the look
-- now saved under a name.
local preset_name = state("")

local function preset_tile(p)
  local look = p.look
  local current = presets.matches(look)
  local thumb = look.wallpaper and wallpaper.thumbnail(look.wallpaper)
  return Box {
    id = "preset:" .. p.name, width = 0, grow = 1, height = 84, radius = style.round(16), clip = true,
    cursor = "pointer", background = style.container_high,
    ring = current and 2.5 or 0,
    hovered = { scale = 1.02 }, pressed = { scale = 0.95 }, animate = { scale = style.quick, ring = style.soft },
    on_click = function()
      if current then return end
      record("preset:" .. p.name)
      restore(look)
    end,
    thumb and Image { thumb, self = "stretch", fit = "cover", enter = { opacity = 0 },
                      animate = { opacity = style.soft } } or false,
    Column { self = "stretch", justify = "end", align = "start", padding = 6,
      Box { radius = style.round(999), background = style.container, padding = { 3, 10 },
        ui.text(p.name, { size = 12, weight = "bold", color = style.on_surface, wrap = true, max_lines = 1,
                          max_width = (PANEL - 36 - 8) / 2 - 32 }) } },
    Row { self = "stretch", justify = "end", padding = 6,
      current and Box { width = 24, height = 24, radius = style.round(12), background = style.primary,
                        justify = "center", align = "center", Icon { "check", size = 16, color = style.on_primary } }
        or Box { id = "preset:" .. p.name .. ":forget", width = 24, height = 24, radius = style.round(12),
                 background = style.container, justify = "center", align = "center", cursor = "pointer",
                 hovered = { background = style.danger_container }, animate = { background = style.soft },
                 on_click = function() presets.remove(p.name) end,
                 Icon { "close", size = 15, color = style.on_surface } } },
  }
end

local function presets_section()
  local list = presets.list()
  local rows = { gap = 8, align = "stretch" }
  for i = 1, #list, 2 do
    rows[#rows + 1] = Row { gap = 8, preset_tile(list[i]),
                            list[i + 1] and preset_tile(list[i + 1]) or Box { width = 0, grow = 1 } }
  end
  local function save()
    presets.save(preset_name.value)
    preset_name.value = ""
  end
  rows[#rows + 1] = Row { gap = 8, align = "center",
    ui.field { id = "preset:name", width = PANEL - 36 - 48, value = preset_name.value,
               placeholder = #list == 0 and "Name this look to keep it" or "Name the look now",
               on_change = function(v) preset_name.value = v end, on_submit = save },
    ui.tooltip { "Save as a preset", id = "tip:preset-save",
                 ui.icon_button { "bookmark_add", id = "preset:save", kind = "filled", on_click = save } } }
  return Column { gap = 8, align = "stretch",
    Row { gap = 8, align = "center",
      Icon { "bookmarks", size = 18, color = style.primary },
      ui.text("Presets", { size = 13, weight = "semibold", color = style.primary, grow = 1 }) },
    ui.text("The widgets, the wallpaper and the style, together.", { size = 12, color = style.on_variant,
                                                                     wrap = true, max_width = PANEL - 36 }),
    Column(rows) }
end

local function style_panel()
  local mode = conf.get("style", "mode", "dark")
  return {
    presets_section(),
    ui.section { "Look", icon = "palette",
      stacked("style:mode", "Mode", ui.segmented {
        id = "mode", small = true, value = mode,
        options = { { "dark", "Dark", "dark_mode" }, { "light", "Light", "light_mode" }, { "auto", "Auto", "brightness_6" } },
        on_change = function(v) set_style("mode", v) end }),
      ui.row { id = "style:glass", title = "Frosted glass", subtitle = "Behind the bar",
               leading = "blur_on", trailing = ui.switch { id = "glass", on = theme.glass,
               on_change = function(on) set_style("glass", tostring(on)) end } },
      style_slider("tint", "Glass tint", "format_color_fill", 0, 1, percent),
      style_slider("blur", "Glass blur", "blur_medium", 0, 1, percent),
      style_slider("opacity", "Panel opacity", "opacity", 0.5, 1, percent),
      style_slider("roundness", "Corners", "rounded_corner", 0, 2, function(v)
        return v < 0.05 and "Square" or v < 0.75 and "Slightly rounded" or v < 1.25 and "Rounded" or "Extra round" end),
    },
    ui.row { id = "style:more", title = "Everything else", subtitle = "Fonts, motion, the bar, in Settings",
             leading = "settings", on_click = function() close() apps.run("callia app settings") end,
             trailing = Icon { "open_in_new", size = 18, color = style.on_variant } },
  }
end

-- The style a slider changed is in theme now: what it showed while moving goes.
callia.on_change(function() return table.concat({ theme.tint, theme.blur, theme.opacity, theme.roundness }, " ") end,
                 function() live.value = {} end)

local titles = {
  widgets = { "Widgets", "widgets", "Drag to move, the corner to resize, ⋯ for options." },
  wallpaper = { "Wallpaper", "wallpaper", "The picture under everything, and how it fits." },
  style = { "Style", "palette", "Presets, light or dark, the glass and the corners. Undo takes them back." },
}

local function panel(g, output)
  local which = tab.value
  local head = titles[which]
  local body = which == "widgets" and widgets_panel(g, output) or which == "wallpaper" and wallpaper_panel()
               or style_panel()
  local scrolls = which ~= "wallpaper"
  -- The wallpapers' own Scroll needs a bounded column; the others scroll whole.
  local content = { id = "panel:" .. which, grow = 1, height = not scrolls and 0 or nil, gap = 16, align = "stretch",
                    enter = { opacity = 0, translate_y = 8 }, animate = { opacity = style.fade, translate_y = style.quick } }
  for _, child in ipairs(body) do content[#content + 1] = child end
  return Column {
    id = "panel", width = PANEL, self = "stretch", padding = 18, gap = 14, align = "stretch",
    radius = style.round(30), background = style.container_low, shadow = style.shadow_high, clip = true,
    enter = { opacity = 0, translate_x = PANEL / 2 }, exit = { opacity = 0, translate_x = PANEL / 2 },
    animate = { opacity = style.fade, translate_x = style.slide },
    on_click = function() end,
    Row { gap = 10, align = "center",
      Icon { head[2], size = 24, color = style.primary },
      ui.text(head[1], { size = 22, weight = "bold", grow = 1 }),
      ui.icon_button { "close", id = "panel:close", size = 36, on_click = function() tab.value = nil end } },
    ui.text(head[3], { size = 13, color = style.on_variant, wrap = true, max_width = PANEL - 36 }),
    scrolls and Scroll { grow = 1, fade = style.edge_fade, height = 0, self = "stretch", Column(content) } or Column(content),
  }
end

-- The whole

local function view()
  -- The surface is the whole output (over the bars too, so the blur is
  -- everywhere); the card is the area the bars leave, where the desktop's
  -- widgets are, and goes back exactly there.
  local W, H = screen.width, screen.height
  local FW, FH = screen.output_width, screen.output_height
  local g = layout.grid(W, H)
  if not g or not FW then return nil end
  local x0, y0 = screen.x or 0, screen.y or 0
  local output = screen.name or ""
  local plain = phase.value == "closing"
  local side = tab.value and PANEL + MARGIN or 0
  local aw, ah = FW - 2 * MARGIN - side, FH - TOP - MARGIN
  local s = math.min(aw / W, ah / H)
  local geometry = plain and { s = 1, tx = x0, ty = y0 }
                   or { s = s, tx = MARGIN + aw / 2 - W / 2, ty = TOP + ah / 2 - H / 2 }
  geometry.x0, geometry.y0 = x0, y0
  local soft = wallpaper.path and wallpaper.thumbnail(wallpaper.path, true)
  return Box {
    self = "stretch",
    -- Behind: the wallpaper, blurred and dimmed.
    not plain and Box { self = "stretch", background = theme.surface, -- Solid: the desktop mustn't show through. enter = { opacity = 0 }, exit = { opacity = 0 },
          animate = { opacity = style.fade },
          soft and Image { soft, self = "stretch", fit = "cover", opacity = 0.8 } or false,
          Box { self = "stretch", background = callia.alpha(style.surface, 0.45) } } or false,
    -- The toolbar and the panel.
    not plain and Column {
      self = "stretch", gap = 0, align = "stretch",
      Row { height = TOP, justify = "center", align = "center", toolbar(output) },
      Row { grow = 1, gap = 0, padding = { 0, MARGIN, MARGIN, 0 }, justify = "end",
            tab.value and panel(g, output) or false },
    } or false,
    -- Last, so it's over them where it is (and only there: it's hit where it's drawn).
    card(g, output, geometry),
  }
end

local keys = ui.keys {
  Escape = function()
    if selected.value then selected.value = nil
    elseif tab.value then tab.value = nil
    else close() end
  end,
  Delete = function()
    local s = selected.value
    if not s then return false end
    local output, id = s:match("^(.-)\t(.*)$")
    edit_layout(function() layout.remove(output, id) end)
    selected.value = nil
  end,
  ["ctrl+z"] = undo,
  ["ctrl+shift+z"] = redo,
  ["ctrl+y"] = redo,
  g = function() show_grid.value = not show_grid.value end,
}

return Layer {
  layer = "top",
  anchor = "fill",
  output = "all",
  exclusive = -1, -- Over the bars: the card is what they leave.
  namespace = "callia-editor",
  visible = function() return open.value end,
  keyboard = function() return compositor.focused() and "exclusive" or "none" end,
  on_key = keys,

  view,
}
