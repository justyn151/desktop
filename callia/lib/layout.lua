-- The desktop's widget layout, desktop.conf: local layout = require "layout".
-- shell/desktop.lua draws it on the desktop, shell/editor.lua edits it, and
-- the desktop's menu adds to it. Each component reads the file as a state,
-- so a change written by one shows in all of them.
--
--   [eDP-1: clock]   a section per widget per output, "OUTPUT: id"
--   kind = clock
--   at = 1 1         its column and row, from the top left
--   size = 4x2       in cells
--   seconds = true   its options
--
-- With no file, a clock shows on every output (output "*").

local widgets = require "widgets"

local layout = {}

layout.path = callia.directory .. "/desktop.conf"
layout.file = files.read(layout.path)
layout.CELL = 120 -- Roughly a cell's side; the grid divides the area evenly.
layout.GAP = 8    -- Between a widget and its cell's edge.

local function size_of(text)
  local w, h = text:match("(%d+)x(%d+)")
  return tonumber(w), tonumber(h)
end
layout.size_of = size_of

function layout.parse(text)
  if not text then
    return { { output = "*", id = "clock", kind = "clock", col = 1, row = 1, w = 4, h = 2, options = {} } }
  end
  local items, current = {}, nil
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
      elseif key == "size" then current.w, current.h = size_of(value)
      elseif key then current.options[key] = value end
    end
  end
  local kept = {}
  for _, item in ipairs(items) do
    local k = widgets.kinds[item.kind]
    if k then
      if not item.w then item.w, item.h = size_of(k.sizes[1]) end
      kept[#kept + 1] = item
    end
  end
  return kept
end

function layout.items() return layout.parse(layout.file.value) end

function layout.text(items)
  local out = { "# callia's desktop widgets, a section per widget per output. The editor (Super + Shift + E)",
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
  return table.concat(out, "\n")
end

-- Written whole, and atomically: a reader never sees half of it.
function layout.write(text)
  local temp = layout.path .. ".new"
  local f = io.open(temp, "w")
  if not f then return end
  f:write(text)
  f:close()
  os.rename(temp, layout.path)
end

-- The default clock belongs to every output until the file is written:
-- then the one it was changed on, and the others, keep a copy each.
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

function layout.on_output(items, output)
  local mine = {}
  for _, item in ipairs(items) do
    if item.output == output or item.output == "*" then mine[#mine + 1] = item end
  end
  return mine
end

function layout.options_of(item)
  local o = {}
  for _, def in ipairs(widgets.kinds[item.kind].options) do o[def.key] = widgets.value(def, item.options[def.key]) end
  return o
end

-- The grid over an area of W by H.
function layout.grid(W, H)
  if not W or not H or W < 1 or H < 1 then return nil end
  local cols, rows = math.max(4, math.floor(W / layout.CELL)), math.max(3, math.floor(H / layout.CELL))
  return { W = W, H = H, cols = cols, rows = rows, cw = W / cols, ch = H / rows }
end

function layout.rect(g, item)
  local GAP = layout.GAP
  return (item.col - 1) * g.cw + GAP, (item.row - 1) * g.ch + GAP, item.w * g.cw - 2 * GAP, item.h * g.ch - 2 * GAP
end

local function overlaps(a, b)
  return a.col < b.col + b.w and b.col < a.col + a.w and a.row < b.row + b.h and b.row < a.row + a.h
end

function layout.fits(g, items, item)
  if item.col < 1 or item.row < 1 or item.col + item.w - 1 > g.cols or item.row + item.h - 1 > g.rows then
    return false
  end
  for _, other in ipairs(items) do
    if other.id ~= item.id and overlaps(other, item) then return false end
  end
  return true
end

-- The first free place for a w by h, nearest (col, row) when given.
function layout.free(g, items, w, h, col, row)
  local best, distance
  for r = 1, g.rows - h + 1 do
    for c = 1, g.cols - w + 1 do
      if layout.fits(g, items, { id = "\0", col = c, row = r, w = w, h = h }) then
        if not col then return c, r end
        local d = (c - col) ^ 2 + (r - row) ^ 2
        if not distance or d < distance then best, distance = { c, r }, d end
      end
    end
  end
  if best then return best[1], best[2] end
  return nil
end

-- Changes: each reads the file, changes it, and writes it back.
function layout.change(output, f)
  local items = concrete(layout.items(), output)
  local result = f(items)
  layout.write(layout.text(items))
  return result
end

function layout.update(output, id, f)
  layout.change(output, function(items)
    for _, item in ipairs(items) do
      if item.output == output and item.id == id then f(item) end
    end
  end)
end

function layout.remove(output, id)
  layout.change(output, function(items)
    for i = #items, 1, -1 do
      if items[i].output == output and items[i].id == id then table.remove(items, i) end
    end
  end)
end

-- A new one of kind name on the output, in the first free place (nearest
-- col, row when given); its id, or nil when there's no room.
function layout.add(output, g, name, col, row)
  local w, h = size_of(widgets.kinds[name].sizes[1])
  return layout.change(output, function(items)
    local taken = {}
    for _, item in ipairs(items) do taken[item.id] = true end
    local id, n = name, 1
    while taken[id] do n = n + 1 id = name .. " " .. n end
    local c, r = layout.free(g, layout.on_output(items, output), w, h, col, row)
    if not c then return nil end
    items[#items + 1] = { output = output, id = id, kind = name, col = c, row = r, w = w, h = h, options = {} }
    return id
  end)
end

-- What the placed kinds use (the player's sampling, the system's timer),
-- in this component: on as the first of a kind is placed, off as the last
-- goes; all off with layout.uses(false).
local using, active = {}, false
local function apply()
  local now = {}
  if active then
    for _, item in ipairs(layout.items()) do
      now[item.kind] = true
      local k = widgets.kinds[item.kind]
      if k.prepare then k.prepare(layout.options_of(item)) end
    end
  end
  for name, k in pairs(widgets.kinds) do
    if k.uses and (now[name] or false) ~= (using[name] or false) then k.uses(now[name] or false) end
  end
  using = now
end
local watching = false
function layout.uses(on)
  active = on
  apply()
  if not watching then
    watching = true
    callia.on_change(function() return layout.file.value or "" end, apply)
  end
end

-- The widgets' colours, one scheme for all of them on an output: seeded
-- with the colour of the wallpaper under them all, dark where it's dark
-- there. Each widget also gets how its own part of the wallpaper looks:
-- busy (how much it varies, 0 to 1) and clash (its own part is light under
-- light ink or dark under dark), for those drawn straight on the wallpaper
-- to put a soft card under themselves. With no wallpaper, the theme's.
local schemes, scheme_count = {}, 0
local function sample(x, y, w, h)
  return screen.output_width and wallpaper.sample((screen.x or 0) + x, (screen.y or 0) + y, w, h,
                                                  screen.output_width, screen.output_height)
end
function layout.colors(g, item)
  local x0, y0, x1, y1 = math.huge, math.huge, 0, 0
  for _, other in ipairs(layout.on_output(layout.items(), screen.name or "")) do
    local x, y, w, h = layout.rect(g, other)
    x0, y0, x1, y1 = math.min(x0, x), math.min(y0, y), math.max(x1, x + w), math.max(y1, y + h)
  end
  local own = sample(layout.rect(g, item))
  local all = x1 > x0 and sample(x0, y0, x1 - x0, y1 - y0) or own -- A preview, on no output.
  if not all or not own then
    return { ink = style.on_surface, muted = style.on_variant, accent = style.primary, on_accent = style.on_primary,
             container = style.primary_container, on_container = style.on_primary_container,
             card = style.container_low, track = style.secondary_container, busy = 0, clash = false,
             dark = theme.mode == "dark" }
  end
  local dark = all.luma < 0.55
  local key = all.color .. (dark and ":dark" or ":light")
  local scheme = schemes[key]
  if not scheme then
    if scheme_count > 64 then schemes, scheme_count = {}, 0 end
    scheme = callia.scheme(all.color, dark)
    schemes[key], scheme_count = scheme, scheme_count + 1
  end
  return { ink = scheme.on_surface, muted = scheme.on_surface_variant, accent = scheme.primary,
           on_accent = scheme.on_primary, container = scheme.primary_container,
           on_container = scheme.on_primary_container, card = scheme.surface_container,
           track = scheme.secondary_container, busy = own.busy, clash = (own.luma < 0.5) ~= dark, dark = dark }
end

-- A widget drawn: its card (or none, for those drawn straight on the
-- wallpaper) and its content, in the colours of the wallpaper under it. t: g, item, w, h (its size in pixels now),
-- cells ({ w, h } it's built for), framed (a card even for those without
-- one), border, lifted (being dragged), extra (more children: handles),
-- still (no enter or exit: the editor, as it opens and closes, draws them
-- exactly over the desktop's own).
function layout.card(t)
  local item, k = t.item, widgets.kinds[t.item.kind]
  local framed = k.frame ~= false or t.framed
  local pad = (k.bleed or not framed) and 0 or 14
  local cells = t.cells or item
  local c = layout.colors(t.g, item)
  local card = {
    id = "w:" .. item.id, self = "start", width = t.w, height = t.h, radius = style.round(26), clip = true,
    background = framed and callia.alpha(c.card, k.frame == false and 0.5 or 0.86) or nil,
    border = t.border and 2 or 0, border_color = style.primary,
    shadow = t.lifted and style.shadow_high or nil,
    scale = t.lifted and 1.03 or 1, opacity = t.lifted and 0.94 or 1,
    enter = not t.still and { opacity = 0, scale = 0.9 } or nil,
    exit = not t.still and { opacity = 0, scale = 0.9 } or nil,
    animate = { opacity = style.fade, scale = style.quick, width = style.slide, height = style.slide,
                border = style.soft, background = style.soft },
    on_click = t.on_click,
    Column {
      self = "stretch", padding = pad, align = "stretch",
      function()
        return k.build { w = cells.w, h = cells.h, width = t.w - 2 * pad, height = t.h - 2 * pad,
                         options = layout.options_of(item), id = "w:" .. item.id, c = c }
      end,
    },
  }
  for _, child in ipairs(t.extra or {}) do card[#card + 1] = child end
  return Box(card)
end

return layout
