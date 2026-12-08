-- The desktop's widgets (1.7): over the wallpaper, under the windows, on
-- a grid of cells that follows the output. They're kept in desktop.conf,
-- beside callia.conf, a section per widget per output:
--
--   [eDP-1: clock]
--   kind = clock
--   at = 1 1        (its column and row, from the top left)
--   size = 4x2      (in cells)
--   seconds = true  (its options)
--
-- Edit mode (Super + Shift + E, `callia msg desktop edit`, or the
-- dashboard's button): the grid shows; drag a widget to move it, its corner
-- to resize it (to the sizes it comes in); click one to set its options in
-- the panel, where new ones are added. Escape or Done ends it; Delete
-- removes the chosen one. The widgets themselves are in lib/widgets.lua.
--
-- Outside edit mode the surface is only as big as the widgets need, and
-- gone where there are none.

local ui = require "ui"
local widgets = require "widgets"

local path = callia.directory .. "/desktop.conf"
local file = files.read(path)
local editing = state(false)
local selected = state(nil) -- "output\tid"
local drag = state(nil)     -- The widget being moved or resized.

local CELL = 120 -- Roughly a cell's side; the grid divides the area evenly.
local GAP = 8    -- Between a widget and its cell's edge.
local PANEL = 340 -- The edit panel's width, at the right with 12 around it.

-- The file

local function parse(text)
  local items = {}
  if not text then
    -- Nothing written yet: a clock, on each output.
    return { { output = "*", id = "clock", kind = "clock", col = 1, row = 1, w = 4, h = 2, options = {} } }
  end
  local current
  for line in (text .. "\n"):gmatch("([^\n]*)\n") do
    local section = line:match("^%s*%[(.-)%]%s*$")
    if section then
      local output, id = section:match("^(.-):%s*(.-)%s*$")
      current = output and { output = output, id = id, kind = id:match("^(%a+)"), col = 1, row = 1, options = {} }
      if current then items[#items + 1] = current end
    elseif current and not line:match("^%s*[#;]") then
      local key, value = line:match("^%s*([%w_]+)%s*=%s*(.-)%s*$")
      if key == "kind" then current.kind = value
      elseif key == "at" then
        local c, r = value:match("(%d+)%D+(%d+)")
        current.col, current.row = tonumber(c) or 1, tonumber(r) or 1
      elseif key == "size" then
        local w, h = value:match("(%d+)x(%d+)")
        current.w, current.h = tonumber(w), tonumber(h)
      elseif key then current.options[key] = value end
    end
  end
  local kept = {}
  for _, item in ipairs(items) do
    local k = widgets.kinds[item.kind]
    if k then
      if not item.w then item.w, item.h = k.sizes[1]:match("(%d+)x(%d+)") item.w, item.h = tonumber(item.w), tonumber(item.h) end
      kept[#kept + 1] = item
    end
  end
  return kept
end

local function items_now() return parse(file.value) end

local function save(items)
  local out = { "# callia's desktop widgets, a section per widget per output. Edit mode (Super + Shift + E)",
                "# writes it; it can be written by hand too.", "" }
  for _, item in ipairs(items) do
    out[#out + 1] = "[" .. item.output .. ": " .. item.id .. "]"
    out[#out + 1] = "kind = " .. item.kind
    out[#out + 1] = "at = " .. item.col .. " " .. item.row
    out[#out + 1] = "size = " .. item.w .. "x" .. item.h
    local keys = {}
    for key in pairs(item.options) do keys[#keys + 1] = key end
    table.sort(keys)
    for _, key in ipairs(keys) do out[#out + 1] = key .. " = " .. tostring(item.options[key]) end
    out[#out + 1] = ""
  end
  local temp = path .. ".new"
  local f = io.open(temp, "w")
  if not f then return end
  f:write(table.concat(out, "\n"))
  f:close()
  os.rename(temp, path)
end

-- The default clock belongs to every output until the file is written:
-- then to the one it was edited on, and the others keep a copy each.
local function concrete(items, output)
  local out = {}
  for _, item in ipairs(items) do
    if item.output == "*" then
      local copy = {}
      for k, v in pairs(item) do copy[k] = v end
      copy.output = output
      out[#out + 1] = copy
    else
      out[#out + 1] = item
    end
  end
  return out
end

local function on_output(items, output)
  local mine = {}
  for _, item in ipairs(items) do
    if item.output == output or item.output == "*" then mine[#mine + 1] = item end
  end
  return mine
end

-- What the placed kinds use (the player's sampling, the system's timer):
-- on as the first of a kind is placed, off as the last goes.
local using = {}
local function options_of(item)
  local k = widgets.kinds[item.kind]
  local o = {}
  for _, def in ipairs(k.options) do o[def.key] = widgets.value(def, item.options[def.key]) end
  return o
end

local function apply_uses()
  local now = {}
  for _, item in ipairs(items_now()) do
    now[item.kind] = true
    local k = widgets.kinds[item.kind]
    if k.prepare then k.prepare(options_of(item)) end
  end
  for name, k in pairs(widgets.kinds) do
    if k.uses and (now[name] or false) ~= (using[name] or false) then k.uses(now[name] or false) end
  end
  using = now
end
apply_uses()
callia.on_change(function() return file.value or "" end, apply_uses)

-- The grid

local function grid()
  local W, H = screen.width, screen.height
  if not W or not H then return nil end
  local cols, rows = math.max(4, math.floor(W / CELL)), math.max(3, math.floor(H / CELL))
  return { W = W, H = H, cols = cols, rows = rows, cw = W / cols, ch = H / rows }
end

local function rect(g, item)
  return (item.col - 1) * g.cw + GAP, (item.row - 1) * g.ch + GAP, item.w * g.cw - 2 * GAP, item.h * g.ch - 2 * GAP
end

local function overlaps(a, b)
  return a.col < b.col + b.w and b.col < a.col + a.w and a.row < b.row + b.h and b.row < a.row + a.h
end

local function fits(g, items, item)
  if item.col < 1 or item.row < 1 or item.col + item.w - 1 > g.cols or item.row + item.h - 1 > g.rows then
    return false
  end
  for _, other in ipairs(items) do
    if other.id ~= item.id and overlaps(other, item) then return false end
  end
  return true
end

-- Where a drag would put its widget: { col, row, w, h, ok }.
local function target(g, items, d)
  local item
  for _, i in ipairs(items) do if i.id == d.id then item = i end end
  if not item then return nil end
  local t = { id = item.id, col = item.col, row = item.row, w = item.w, h = item.h }
  if d.mode == "move" then
    local x, y = rect(g, item)
    t.col = math.max(1, math.min(g.cols - item.w + 1, math.floor((x + d.px - d.sx) / g.cw + 0.5) + 1))
    t.row = math.max(1, math.min(g.rows - item.h + 1, math.floor((y + d.py - d.sy) / g.ch + 0.5) + 1))
  else
    local x, y, w, h = rect(g, item)
    local want_w, want_h = (w + d.px - d.sx + 2 * GAP) / g.cw, (h + d.py - d.sy + 2 * GAP) / g.ch
    local best, distance
    for _, size in ipairs(widgets.kinds[item.kind].sizes) do
      local sw, sh = size:match("(%d+)x(%d+)")
      sw, sh = tonumber(sw), tonumber(sh)
      local dd = (sw - want_w) ^ 2 + (sh - want_h) ^ 2
      if not distance or dd < distance then best, distance = { sw, sh }, dd end
    end
    t.w, t.h = best[1], best[2]
  end
  t.ok = fits(g, items, t)
  return t
end

-- Changes

local function change(output, f)
  local items = concrete(items_now(), output)
  f(items)
  save(items)
end

local function update(output, id, f)
  change(output, function(items)
    for _, item in ipairs(items) do
      if item.output == output and item.id == id then f(item) end
    end
  end)
end

local function remove(output, id)
  change(output, function(items)
    for i = #items, 1, -1 do
      if items[i].output == output and items[i].id == id then table.remove(items, i) end
    end
  end)
  selected.value = nil
end

local function add(output, g, name)
  local k = widgets.kinds[name]
  local w, h = k.sizes[1]:match("(%d+)x(%d+)")
  w, h = tonumber(w), tonumber(h)
  change(output, function(items)
    local mine = on_output(items, output)
    local taken = {}
    for _, item in ipairs(items) do taken[item.id] = true end
    local id, n = name, 1
    while taken[id] do n = n + 1 id = name .. " " .. n end
    for row = 1, g.rows - h + 1 do
      for col = 1, g.cols - w + 1 do
        local new = { output = output, id = id, kind = name, col = col, row = row, w = w, h = h, options = {} }
        if fits(g, mine, new) then
          items[#items + 1] = new
          selected.value = output .. "\t" .. id
          return
        end
      end
    end
  end)
end

local function set_editing(on)
  editing.value = on
  if not on then selected.value, drag.value = nil, nil end
end

callia.on_message(function(what)
  if what == "edit" then set_editing(not editing.value)
  elseif what == "show" then set_editing(true)
  elseif what == "done" or what == "hide" then set_editing(false) end
end)

-- Drawing


local function widget(g, item, ox, oy, d, t)
  local k = widgets.kinds[item.kind]
  local x, y, w, h = rect(g, item)
  local moving = d and d.id == item.id
  if moving and d.mode == "move" then
    x, y = x + d.px - d.sx, y + d.py - d.sy
  elseif moving and t then
    w, h = t.w * g.cw - 2 * GAP, t.h * g.ch - 2 * GAP
  end
  local cells = moving and t and d.mode == "resize" and t or item
  local chosen = editing.value and selected.value == item.output .. "\t" .. item.id
  local framed = k.frame ~= false or editing.value
  local pad = (k.bleed or not framed) and 0 or 14
  return Box {
    self = "stretch", padding = { y - oy, 0, 0, x - ox },
    Box {
      id = "w:" .. item.id, self = "start", width = w, height = h, radius = style.round(26), clip = true,
      background = framed and callia.alpha(style.container_low, k.frame == false and 0.5 or 0.86) or nil,
      border = (chosen or moving) and 2 or 0, border_color = style.primary,
      shadow = moving and style.shadow_high or nil,
      scale = moving and d.mode == "move" and 1.02 or 1, opacity = moving and 0.92 or 1,
      enter = { opacity = 0, scale = 0.9 }, exit = { opacity = 0, scale = 0.9 },
      animate = { opacity = style.fade, scale = style.quick, width = style.slide, height = style.slide },
      Column {
        self = "stretch", padding = pad, align = "stretch",
        function()
          return k.build { w = cells.w, h = cells.h, width = w - 2 * pad, height = h - 2 * pad,
                           options = options_of(item), id = "w:" .. item.id }
        end,
      },
      -- The corner that resizes it, in edit mode.
      editing.value and Box {
        self = "end", width = 22, height = 22, radius = style.round(11), justify = "center", align = "center",
        background = style.primary, translate_x = -6, translate_y = -6,
        Icon { "open_in_full", size = 13, color = style.on_primary, rotation = 90 },
      } or nil,
    },
  }
end

local function cells(g)
  local rows = { self = "stretch", gap = 0, enter = { opacity = 0 }, exit = { opacity = 0 },
                 animate = { opacity = style.fade } }
  for _ = 1, g.rows do
    local row = { gap = 0, height = g.ch, self = "stretch" }
    for _ = 1, g.cols do
      row[#row + 1] = Box { width = 0, grow = 1, height = g.ch, padding = GAP,
                            Box { self = "stretch", radius = style.round(20),
                                  background = callia.alpha(style.on_surface, 0.05),
                                  border = 1, border_color = callia.alpha(style.on_surface, 0.08) } }
    end
    rows[#rows + 1] = Row(row)
  end
  return Column(rows)
end

local function option_row(output, item, def)
  local value = widgets.value(def, item.options[def.key])
  local function set(v) update(output, item.id, function(i) i.options[def.key] = tostring(v) end) end
  local control
  if def.kind == "switch" then
    control = ui.switch { id = "opt:" .. def.key, on = value, on_change = set }
  elseif def.kind == "choice" then
    control = ui.segmented { id = "opt:" .. def.key, small = true, value = tostring(value), options = def.choices,
                             on_change = set }
  else
    control = ui.field { id = "opt:" .. def.key, width = 170, value = tostring(value), on_submit = set }
  end
  return ui.row { id = "row:" .. def.key, title = def.title, trailing = control }
end

local function panel(g, output, items)
  local chosen
  for _, item in ipairs(items) do
    if selected.value == output .. "\t" .. item.id then chosen = item end
  end
  local list = { gap = 2, align = "stretch" }
  for _, name in ipairs(widgets.order) do
    local k = widgets.kinds[name]
    list[#list + 1] = ui.row {
      id = "add:" .. name, title = k.title, subtitle = table.concat(k.sizes, ", "), leading = k.icon,
      on_click = function() add(output, g, name) end,
      trailing = Icon { "add", size = 20, color = style.on_variant },
    }
  end
  local about
  if chosen then
    local k = widgets.kinds[chosen.kind]
    local sizes = {}
    for _, s in ipairs(k.sizes) do sizes[#sizes + 1] = { s, (s:gsub("x", " × ")) } end
    local rows = { "Size",
      ui.row { id = "row:size", title = "Cells", trailing = ui.segmented {
        id = "opt:size", small = true, value = chosen.w .. "x" .. chosen.h, options = sizes,
        on_change = function(s)
          local w, h = s:match("(%d+)x(%d+)")
          local t = { id = chosen.id, col = chosen.col, row = chosen.row, w = tonumber(w), h = tonumber(h) }
          if fits(g, items, t) then update(output, chosen.id, function(i) i.w, i.h = t.w, t.h end) end
        end } } }
    local parts = { id = "about:" .. chosen.id, gap = 12, align = "stretch",
      enter = { opacity = 0, translate_y = -6 }, animate = { opacity = style.fade, translate_y = style.quick },
      Row { gap = 10, align = "center",
        Box { width = 40, height = 40, radius = style.round(20), justify = "center", align = "center",
              background = style.secondary_container,
              Icon { k.icon, size = 20, color = style.on_secondary_container } },
        ui.text(k.title, { size = 17, weight = "bold", grow = 1 }),
        ui.button { "Remove", icon = "delete", kind = "danger", size = "small",
                    on_click = function() remove(output, chosen.id) end } },
      ui.section(rows),
    }
    local opts = { "Options" }
    for _, def in ipairs(k.options) do opts[#opts + 1] = option_row(output, chosen, def) end
    if #opts > 1 then parts[#parts + 1] = ui.section(opts) end
    about = Column(parts)
  end
  return Column {
      id = "panel", width = PANEL, self = "stretch", padding = 16, gap = 16, align = "stretch",
      radius = style.round(28), background = style.surface, border = 1, border_color = style.outline,
      shadow = style.shadow_high, clip = true,
      enter = { opacity = 0, translate_x = 40 }, exit = { opacity = 0, translate_x = 40 },
      animate = { opacity = style.fade, translate_x = style.slide },
      on_click = function() end,
      Row { gap = 10, align = "center",
        Column { grow = 1, gap = 2,
          ui.text("Desktop", { size = 22, weight = "bold" }),
          ui.text("Drag to move, the corner to resize", { size = 12, color = style.on_variant }) },
        ui.button { "Done", kind = "filled", on_click = function() set_editing(false) end } },
      Scroll { grow = 1, self = "stretch",
        Column { gap = 16, align = "stretch",
          about or false,
          ui.section { "Add a widget", Column(list) },
        },
      },
  }
end

local function view()
  local g = grid()
  if not g then return nil end
  local output = screen.name or ""
  local items = on_output(items_now(), output)
  local edit = editing.value
  local d = drag.value
  d = d and d.output == output and d or nil
  local t = d and target(g, items, d)
  -- Outside edit mode the surface starts where the widgets do.
  local ox, oy = 0, 0
  if not edit and #items > 0 then
    ox, oy = math.huge, math.huge
    for _, item in ipairs(items) do
      local x, y = rect(g, item)
      ox, oy = math.min(ox, x), math.min(oy, y)
    end
  end
  local layers = { self = "stretch" }
  if edit then layers[#layers + 1] = cells(g) end
  -- Where a drag will land.
  if t then
    local x, y, w, h = rect(g, t)
    layers[#layers + 1] = Box { self = "stretch", padding = { y, 0, 0, x },
      Box { id = "landing", self = "start", width = w, height = h, radius = style.round(26),
            border = 2, border_color = t.ok and style.primary or style.danger,
            background = callia.alpha(t.ok and style.primary or style.danger, 0.1),
            animate = { width = style.quick, height = style.quick } } }
  end
  for _, item in ipairs(items) do
    if not (d and d.id == item.id) then layers[#layers + 1] = widget(g, item, ox, oy, d, t) end
  end
  for _, item in ipairs(items) do -- The one dragged, over the others.
    if d and d.id == item.id then layers[#layers + 1] = widget(g, item, ox, oy, d, t) end
  end
  if edit then
    -- Drags start here: on a widget, its corner, or nothing. The panel is
    -- inside it, so what's pressed on the panel's own controls goes to them
    -- and the rest of the panel is left alone.
    layers[#layers + 1] = Row {
      id = "grab", self = "stretch", justify = "end", padding = 12, cursor = d and "grab" or "default",
      on_drag = function(fx, fy, phase)
        local px, py = fx * g.W, fy * g.H
        if phase == "start" and px >= g.W - PANEL - 24 then return end
        if phase == "start" then
          local hit
          for _, item in ipairs(items) do
            local x, y, w, h = rect(g, item)
            if px >= x and px <= x + w and py >= y and py <= y + h then hit = { item = item, x = x, y = y, w = w, h = h } end
          end
          if not hit then
            selected.value = nil
            return
          end
          local corner = px >= hit.x + hit.w - 28 and py >= hit.y + hit.h - 28
          drag.value = { output = output, id = hit.item.id, mode = corner and "resize" or "move",
                         sx = px, sy = py, px = px, py = py, moved = false }
        elseif drag.value then
          local now = drag.value
          local moved = now.moved or math.abs(px - now.sx) + math.abs(py - now.sy) > 6
          local next = { output = now.output, id = now.id, mode = now.mode, sx = now.sx, sy = now.sy,
                         px = px, py = py, moved = moved }
          if phase == "end" then
            drag.value = nil
            selected.value = output .. "\t" .. now.id
            if moved then
              local land = target(g, items, next)
              if land and land.ok then
                update(output, now.id, function(i) i.col, i.row, i.w, i.h = land.col, land.row, land.w, land.h end)
              end
            end
          else
            drag.value = next
          end
        end
      end,
      panel(g, output, items),
    }
  end
  return Box(layers)
end

-- The surface: the area the bars leave while editing; outside it, the box
-- the widgets take. Whether there's one at all is decided for every output
-- at once (screen is nil then): while any output has widgets; an output
-- without any gets a single pixel.
local function bounds()
  local g = grid()
  if not g then return nil end
  local items = on_output(items_now(), screen.name or "")
  if #items == 0 then return { x = 0, y = 0, w = 1, h = 1 } end -- None here: a dot that takes nothing.
  local x0, y0, x1, y1 = math.huge, math.huge, 0, 0
  for _, item in ipairs(items) do
    local x, y, w, h = rect(g, item)
    x0, y0, x1, y1 = math.min(x0, x), math.min(y0, y), math.max(x1, x + w), math.max(y1, y + h)
  end
  return { x = math.floor(x0), y = math.floor(y0), w = math.ceil(x1 - x0), h = math.ceil(y1 - y0) }
end

return Layer {
  layer = "bottom",
  output = "all",
  exclusive = 0, -- Clear of the bars.
  namespace = "callia-desktop",
  visible = function() return editing.value or #items_now() > 0 end,
  anchor = function() return editing.value and "fill" or { "top", "left" } end,
  margin = function()
    local b = not editing.value and bounds()
    return b and { b.y, 0, 0, b.x } or 0
  end,
  width = function()
    local b = not editing.value and bounds()
    return b and b.w or nil
  end,
  height = function()
    local b = not editing.value and bounds()
    return b and b.h or nil
  end,
  input = function() return editing.value or "shape" end,
  keyboard = function() return editing.value and compositor.focused() and "exclusive" or "none" end,
  on_key = function(key)
    if key == "Escape" then set_editing(false) return true end
    if key == "Delete" and selected.value then
      local output, id = selected.value:match("^(.-)\t(.*)$")
      remove(output, id)
      return true
    end
    return false
  end,

  view,
}
