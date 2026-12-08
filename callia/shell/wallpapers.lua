-- The wallpaper picker: Super+W (`callia msg wallpapers toggle`), in one
-- of three styles, callia.conf's [wallpapers] style (the buttons at the
-- end of its header switch it):
--
--   accordion  every wallpaper in wall.conf's [browser] directories a thin
--              strip leaning away; the selected one opens into a card in
--              the middle, and the strips slide along as it moves
--   wall       all of them as a wall of tiles in rows of one height, each
--              at its own shape, scrolling down; for folders too big to
--              go through a dozen at a time
--   depth      a stack going back into the screen: the chosen one a large
--              card in front, the next ones behind it, each smaller, higher
--              and darker; moving on, the front one flies past and the
--              stack comes a step closer
--
-- The screen behind takes the selected one's colours, blurred and
-- darkened. The dots above keep the wallpapers of one colour; typing
-- searches their names (BackSpace erases).
--
--   Left, Right                move          Enter, a click on the chosen one   apply
--   Up, Down                   accordion: colour; wall: the row above, below;
--                              depth: deeper into the stack, back out
--   Tab, Shift+Tab             colour        Home, End                          first, last
--   the wheel                  accordion, depth: move; wall: scroll
--   Page Up, Page Down         wall: a screenful of rows
--   Escape                     clear the search, then close

local ui = require "ui"
local conf = require "conf"
local modal = ui.motion("modal") -- How it opens and closes.
local font = style.font
local card_w, card_h = 760, 428 -- The selected one.
local strip_w, strip_h = 54, 380
local gap = 10
local side = 6                  -- Strips shown on each side.
local lean = 34                 -- Degrees the strips turn away.

local tone = style.tone
local surface = style.surface
local container = style.container
local on_surface = style.on_surface
local on_variant = style.on_variant
local primary = style.primary

local slide = style.slide
local soft = style.soft

local icons = { search = "search", close = "close", check = "check", image = "image",
                accordion = "view_carousel", wall = "grid_view", depth = "stacks" }

-- The style: accordion, wall or depth.
local styles = { accordion = true, wall = true, depth = true }
local function picker_style()
  local name = conf.get("wallpapers", "style", "accordion")
  return styles[name] and name or "accordion"
end

-- The colour dots: a wallpaper belongs to the one nearest its hue. Each
-- dot is the primary of the Material scheme grown from its hue; grey is
-- the outline.
local function hue_seed(h)
  -- A saturated colour of hue h (HSV, full value and saturation).
  local function f(n)
    local k = (n + h / 60) % 6
    return 1 - math.max(0, math.min(k, 4 - k, 1))
  end
  return string.format("#%02x%02x%02x", math.floor(f(5) * 255 + 0.5), math.floor(f(3) * 255 + 0.5),
                       math.floor(f(1) * 255 + 0.5))
end
local dots = {
  { "red", nil, 0 }, { "orange", nil, 28 }, { "yellow", nil, 52 }, { "green", nil, 120 }, { "teal", nil, 170 },
  { "blue", nil, 220 }, { "purple", nil, 275 }, { "pink", nil, 325 }, { "grey", nil, nil },
}
local function dot_colour(d)
  if not d[3] then return style.outline end
  -- The light scheme's primary: deep enough that red and orange stay apart in either mode.
  return callia.scheme(hue_seed(d[3]), false, "vibrant").primary
end

local function dot_of(w)
  if w.neutral then return "grey" end
  if not w.hue then return nil end
  local best, distance = nil, 361
  for _, d in ipairs(dots) do
    if d[3] then
      local delta = math.abs(w.hue - d[3]) % 360
      delta = math.min(delta, 360 - delta)
      if delta < distance then best, distance = d[1], delta end
    end
  end
  return best
end

-- Kept across runs: writing callia.conf (the header's style buttons do)
-- runs the component again, and the picker stays as it was.
local open = callia.keep("open", false)
callia.on_change(function() return open.value end, function(on) if on then ui.only("wallpapers") end end) -- One open at a time.
local query = callia.keep("query", "")
local colour = callia.keep("colour", nil) -- A dot's name, or nil for all.
local selected = callia.keep("selected", 1)
local want = nil          -- A path to select once the list is built.

local function close() open.value = false end

local function matches()
  local q = query.value:lower()
  local list = {}
  for _, w in ipairs(wallpaper.list()) do
    if (q == "" or w.name:lower():find(q, 1, true))
      and (not colour.value or dot_of(w) == colour.value) then
      list[#list + 1] = w
    end
  end
  return list
end

local function index_of(list, path)
  for i, w in ipairs(list) do
    if w.path == path then return i end
  end
  return nil
end

-- The wall's, defined below.
local wall_size, wall_layout
local opened_row = 1 -- The chosen one's row when the picker opened: the rows stagger in from it.

local function show()
  query.value, colour.value = "", nil
  local list = matches()
  selected.value = index_of(list, wallpaper.path) or 1
  if picker_style() == "wall" then
    opened_row = wall_layout(list, (wall_size())).where[selected.value] or 1
  end
  open.value = true
end

callia.on_message(function(what)
  if what == "toggle" then
    if open.value then close() else show() end
  elseif what == "show" then show()
  elseif what == "hide" then close()
  elseif what == "rescan" then wallpaper.rescan()
  end
end)

-- Keep the same wallpaper selected while the filter changes, when it's
-- still there.
local function refilter(apply)
  local before = matches()[selected.value]
  apply()
  local list = matches()
  selected.value = before and index_of(list, before.path) or 1
end

local function move(by)
  local count = #matches()
  if count == 0 then return end
  selected.value = math.max(1, math.min(count, selected.value + by))
end

local function apply(w)
  if not w then return end
  local ok = wallpaper.set(w.path)
  if ok then close() end
end

local function cycle_colour(by)
  local at = 0
  for i, d in ipairs(dots) do
    if d[1] == colour.value then at = i end
  end
  at = (at + by) % (#dots + 1)
  refilter(function() colour.value = at > 0 and dots[at][1] or nil end)
end

-- The wall: rows of one height (a Scroll of items needs that), each as
-- many wallpapers as fit at their own shapes, then widened or narrowed a
-- little to fill the row exactly (the picture covers its tile, so that's a
-- small crop, not a stretch). The last row keeps its widths.
local wall_gap = 10
local wall_height = 200 -- Each row.

-- From the screen when building; from the last build's when a key or a
-- message asks (screen is only there while building).
local seen_w, seen_h = 1920, 1080
function wall_size()
  if screen and screen.width then seen_w, seen_h = screen.width, screen.height end
  return math.floor(math.min(seen_w - 120, 1720)), math.floor(math.min(seen_h - 290, 880))
end

local function wall_page() return math.max(1, math.floor(select(2, wall_size()) / (wall_height + wall_gap))) end

-- Width over height: its own once the worker has seen it, 16:9 until then.
local function shape(w)
  local a = w.width and w.height and w.height > 0 and w.width / w.height or 16 / 9
  return math.max(0.5, math.min(3.2, a))
end

-- { rows = { { first, last, items, widths }, ... }, where = { [index] = row } },
-- kept while the list and the width are the same, so each row's table is too
-- (the Scroll builds a row again only when its table changes).
local memo = {}
function wall_layout(list, width)
  local known = 0
  for _, w in ipairs(list) do if w.width then known = known + 1 end end
  local sig = table.concat({ query.value, tostring(colour.value), width, #list, known,
                             list[1] and list[1].path or "", list[#list] and list[#list].path or "" }, "\0")
  if memo.sig == sig then return memo end
  local rows, where = {}, {}
  local i, n = 1, #list
  while i <= n do
    local sum, j = shape(list[i]), i + 1
    while j <= n do
      local a = shape(list[j])
      local with = (sum + a) * wall_height + (j - i) * wall_gap
      if with > width then
        -- Take it when that's nearer the row's height than leaving it out.
        local without = sum * wall_height + (j - i - 1) * wall_gap
        if with - width < width - without then sum, j = sum + a, j + 1 end
        break
      end
      sum, j = sum + a, j + 1
    end
    local last = j - 1
    local gaps = (last - i) * wall_gap
    local scale = (width - gaps) / (sum * wall_height)
    if last == n then scale = math.min(scale, 1) end
    local row = { first = i, last = last, items = {}, widths = {} }
    local used = 0
    for k = i, last do
      local wd = math.floor(shape(list[k]) * wall_height * scale)
      row.items[#row.items + 1], row.widths[#row.widths + 1] = list[k], wd
      used = used + wd
      where[k] = #rows + 1
    end
    if scale ~= 1 or last ~= n then row.widths[#row.widths] = row.widths[#row.widths] + (width - gaps - used) end
    rows[#rows + 1] = row
    i = last + 1
  end
  memo = { sig = sig, rows = rows, where = where }
  return memo
end

-- Up or down by rows: to the one nearest straight above or below.
local function move_rows(by)
  local list = matches()
  if #list == 0 then return end
  local layout = wall_layout(list, (wall_size()))
  local at = math.max(1, math.min(#list, selected.value))
  local r = layout.where[at]
  local row = layout.rows[r]
  local x = 0
  for k = 1, at - row.first do x = x + row.widths[k] + wall_gap end
  x = x + row.widths[at - row.first + 1] / 2
  local to = math.max(1, math.min(#layout.rows, r + by))
  if to == r then -- Past the first or last row: its first or last.
    selected.value = by < 0 and 1 or #list
    return
  end
  local target, left = layout.rows[to], 0
  selected.value = target.last
  for k, wd in ipairs(target.widths) do
    if x < left + wd + wall_gap then
      selected.value = target.first + k - 1
      break
    end
    left = left + wd + wall_gap
  end
end

local function on_key(key, mods, text)
  if key == "BackSpace" then
    if query.value ~= "" then
      refilter(function() query.value = query.value:gsub("[%z\1-\127\194-\244][\128-\191]*$", "") end)
    end
  elseif text and text ~= "" and not mods.ctrl and not mods.alt and not mods.super
         and text:byte(1) >= 32 and text:byte(1) ~= 127 then
    refilter(function() query.value = query.value .. text end)
  elseif key == "Escape" then
    if query.value ~= "" then refilter(function() query.value = "" end) else close() end
  elseif key == "Left" then move(-1)
  elseif key == "Right" then move(1)
  elseif key == "Home" then move(-math.huge)
  elseif key == "End" then move(math.huge)
  elseif key == "Tab" then cycle_colour(1)
  elseif key == "ISO_Left_Tab" then cycle_colour(-1)
  elseif key == "Up" then
    local now = picker_style()
    if now == "wall" then move_rows(-1) elseif now == "depth" then move(1) else cycle_colour(-1) end
  elseif key == "Down" then
    local now = picker_style()
    if now == "wall" then move_rows(1) elseif now == "depth" then move(-1) else cycle_colour(1) end
  elseif key == "Page_Up" and picker_style() == "wall" then move_rows(-wall_page())
  elseif key == "Page_Down" and picker_style() == "wall" then move_rows(wall_page())
  elseif key == "Return" then apply(matches()[selected.value])
  elseif mods.ctrl and key == "u" then refilter(function() query.value = "" end)
  else return false
  end
  return true
end

local function stem(name) return (name:gsub("%.[^.]+$", "")) end

-- One wallpaper: the card when selected, a leaning strip otherwise.
local function item(w, offset, index)
  local chosen = offset == 0
  local distance = math.abs(offset)
  local thumb = wallpaper.thumbnail(w.path)
  local current = w.path == wallpaper.path
  return Box {
    id = w.path,
    width = chosen and card_w or strip_w,
    height = chosen and card_h or strip_h - distance * 10,
    radius = style.round(chosen and 26 or 16),
    clip = true,
    background = container,
    tilt = chosen and 0 or (offset < 0 and lean or -lean),
    perspective = 900,
    opacity = chosen and 1 or math.max(0.25, 1 - distance * 0.12),
    border = chosen and 2 or 0,
    border_color = callia.alpha(on_surface, 0.85),
    shadow = chosen and style.shadow_high or style.shadow,
    cursor = "pointer",
    on_click = function()
      if chosen then apply(w) else selected.value = index end
    end,
    hovered = not chosen and { opacity = 1 } or nil,
    enter = { opacity = 0, scale = 0.9 },
    exit = { opacity = 0, scale = 0.9 },
    animate = {
      width = slide, height = slide, tilt = slide, position = slide, radius = slide,
      opacity = soft, scale = slide, border = soft,
    },
    thumb and Image { thumb, self = "stretch", fit = "cover", enter = { opacity = 0 }, animate = { opacity = soft } }
      or Icon { icons.image, size = chosen and 40 or 18, color = on_variant },
    -- The one that's on now.
    chosen and current and Column {
      self = "stretch", padding = 14, align = "start", justify = "start",
      Row {
        height = 30, radius = style.round(15), padding = { 0, 12 }, gap = 6, align = "center",
        background = style.inverse,
        enter = { opacity = 0, scale = 0.8 }, animate = { opacity = soft, scale = style.slide },
        Icon { icons.check, size = 15, weight = 600, color = style.on_inverse },
        Text { "Current", font = font .. ":semibold", size = 12, color = style.on_inverse },
      },
    } or nil,
  }
end

local function none(height)
  return Column {
    id = "none", height = height, gap = 8, align = "center", justify = "center",
    enter = { opacity = 0 },
    Text { wallpaper.list()[1] and "No wallpapers match" or "No wallpapers found",
           font = font .. ":semibold", size = 18, color = on_surface },
    Text { wallpaper.list()[1] and "Escape clears the search" or "wall.conf's [browser] directories has none",
           font = font, size = 13, color = on_variant },
  }
end

local function accordion()
  local list = matches()
  if #list == 0 then return none(card_h) end
  local at = math.max(1, math.min(#list, selected.value))
  local items = {}
  for offset = -side, side do
    local w = list[at + offset]
    -- Room where the list runs out, so the card stays in the middle.
    items[#items + 1] = w and item(w, offset, at + offset) or Box { width = strip_w, height = 1 }
  end
  return Row {
    id = "accordion", gap = gap, height = card_h + 20,
    on_scroll = function(down, right)
      local by = (down ~= 0 and down) or right or 0
      if by ~= 0 then move(by > 0 and 1 or -1) end
    end,
    items,
  }
end

-- One wallpaper on the wall: its tile (a small thumbnail), a check on the
-- one that's on now, and on the chosen one a ring that travels from the
-- last chosen.
local tile_radius = style.round(14)
local function tile(w, index, width, chosen)
  local thumb = wallpaper.thumbnail(w.path, "tile")
  return Box {
    id = "tile:" .. w.path, width = width, height = wall_height, cursor = "pointer",
    hovered = { scale = 1.03 }, pressed = { scale = 0.97 },
    animate = { scale = style.quick },
    on_click = function()
      if chosen then apply(w) else selected.value = index end
    end,
    Box {
      self = "stretch", radius = tile_radius, clip = true, background = container,
      justify = "center", align = "center",
      thumb and Image { thumb, self = "stretch", fit = "cover", enter = { opacity = 0 }, animate = { opacity = soft } }
        or Icon { icons.image, size = 22, color = on_variant },
      w.path == wallpaper.path and Column {
        self = "stretch", padding = 8, align = "start", justify = "start",
        Box { width = 26, height = 26, shape = "circle", background = style.inverse, justify = "center", align = "center",
              Icon { icons.check, size = 16, weight = 600, color = style.on_inverse } },
      } or nil,
    },
    chosen and Box { travel = "wallpapers:ring", self = "stretch", radius = tile_radius, border = 3,
                     border_color = primary } or nil,
  }
end

-- A row of the wall, as the Scroll asks for it (the same function each build).
local function wall_row(row, r)
  local chosen = selected.value
  local t = { gap = wall_gap, height = wall_height,
              enter = style.stagger_from,
              animate = style.stagger(math.max(1, math.min(8, math.abs(r - opened_row) + 1)), {}) }
  for k, w in ipairs(row.items) do
    local index = row.first + k - 1
    t[#t + 1] = tile(w, index, row.widths[k], index == chosen)
  end
  return Row(t)
end
local function wall_key(row) return row.items[1].path end

local function wall()
  local list = matches()
  local width, height = wall_size()
  if #list == 0 then return Box { width = width, height = height, none(height) } end
  local layout = wall_layout(list, width)
  local r = layout.where[math.max(1, math.min(#list, selected.value))] or 1
  return Scroll {
    id = "wall", width = width, height = height, gap = wall_gap,
    items = layout.rows, row = wall_row, row_height = wall_height, key = wall_key,
    start = r, follow = r,
    on_click = function() end, -- A click between tiles doesn't close the picker.
  }
end

-- The depth: the chosen card in front and depth_back behind it, each a
-- step smaller, higher and darker. The one before the chosen is drawn too,
-- past the front and gone, so moving on it flies out; the last behind is
-- clear, so the next to come fades in. Every card is keyed by its path, so
-- a move springs each to its new place.
local depth_back = 6
local depth_step = 0.88 -- Each card behind, this much of the one before.

local function depth_size()
  wall_size() -- Notes the screen's size while building.
  -- Half the screen's width, as long as the stack (the card and four
  -- steps above it) leaves the header and the caption room.
  local width = math.floor(math.min(seen_w * 0.5, 900, (seen_h - 250) / (9 / 16 * 1.56)))
  return width, math.floor(width * 9 / 16)
end

local function depth_card(w, index, k, cw, ch, rise)
  local front = k == 0
  local scale, y = 1, 0
  if k > 0 then
    scale = depth_step ^ k
    for i = 1, k do y = y - rise * depth_step ^ (i - 1) end
  elseif k < 0 then
    scale, y = 1.18, ch * 0.9
  end
  y = y + rise * 2 -- The front one at the foot of the box, the stack rising above it.
  local thumb = wallpaper.thumbnail(w.path)
  return Box {
    id = "depth:" .. w.path, width = cw, height = ch,
    radius = style.round(front and 26 or 22), clip = true, background = container,
    translate_y = y, scale = scale,
    opacity = (k < 0 or k == depth_back) and 0 or 1,
    border = front and 2 or 0, border_color = callia.alpha(on_surface, 0.85),
    shadow = front and style.shadow_high or style.shadow,
    cursor = k >= 0 and "pointer" or nil,
    on_click = k >= 0 and function()
      if front then apply(w) else selected.value = index end
    end or nil,
    enter = { opacity = 0 },
    exit = { opacity = 0 },
    -- The one flying past goes quickly, so it doesn't veil the new front one.
    animate = { translate_y = slide, scale = slide, border = soft, radius = slide,
                opacity = k < 0 and ease { duration = 0.16, curve = "out" } or soft },
    thumb and Image { thumb, self = "stretch", fit = "cover", enter = { opacity = 0 }, animate = { opacity = soft } }
      or Icon { icons.image, size = 40, color = on_variant },
    -- Behind: darker the further back.
    Box { self = "stretch", background = callia.alpha("#000000", k > 0 and math.min(0.62, 0.13 * k) or 0),
          animate = { background = soft } },
    front and w.path == wallpaper.path and Column {
      self = "stretch", padding = 14, align = "start", justify = "start",
      Row {
        height = 30, radius = style.round(15), padding = { 0, 12 }, gap = 6, align = "center",
        background = style.inverse,
        enter = { opacity = 0, scale = 0.8 }, animate = { opacity = soft, scale = style.slide },
        Icon { icons.check, size = 15, weight = 600, color = style.on_inverse },
        Text { "Current", font = font .. ":semibold", size = 12, color = style.on_inverse },
      },
    } or nil,
  }
end

local function depth()
  local list = matches()
  local cw, ch = depth_size()
  local rise = math.floor(ch * 0.14)
  local height = ch + rise * 4
  if #list == 0 then return none(height) end
  local at = math.max(1, math.min(#list, selected.value))
  local cards = {}
  -- Back to front, so the front is drawn last; the one flying past after it.
  for k = depth_back, -1, -1 do
    local w = list[at + k]
    if w then cards[#cards + 1] = depth_card(w, at + k, k, cw, ch, rise) end
  end
  return Box {
    id = "depth", width = math.floor(cw * 1.2), height = height,
    justify = "center", align = "center",
    on_click = function() end, -- A click beside the cards doesn't close the picker.
    on_scroll = function(down, right)
      local by = (down ~= 0 and down) or right or 0
      if by ~= 0 then move(by > 0 and 1 or -1) end
    end,
    cards,
  }
end

-- A colour dot: a circle, or a cookie ringed when it's the filter.
local function dot(d)
  local on = colour.value == d[1]
  return Box {
    id = "dot-" .. d[1], width = 30, height = 30, justify = "center", align = "center",
    shape = on and "cookie9" or "circle", border = on and 2 or 0, border_color = on_surface,
    hovered = { scale = 1.12 }, pressed = { scale = 0.92 },
    animate = { scale = slide, border = soft, shape = style.morph },
    cursor = "pointer",
    on_click = function() refilter(function() colour.value = (not on) and d[1] or nil end) end,
    Box { width = on and 20 or 18, height = on and 20 or 18, shape = on and "cookie9" or "circle",
          background = dot_colour(d), animate = { shape = style.morph, width = slide, height = slide } },
  }
end

-- The header's style buttons: the one in use filled.
local function style_button(name, label)
  local on = picker_style() == name
  return Box {
    id = "style:" .. name, width = 36, height = 36, radius = style.round(on and 12 or 18),
    justify = "center", align = "center", cursor = "pointer",
    background = on and style.secondary_container or style.clear,
    hovered = { background = on and style.secondary_container or callia.alpha(on_surface, 0.08) },
    pressed = { scale = 0.92 },
    animate = { background = soft, radius = style.quick, scale = style.quick },
    on_click = function() if not on then conf.set(conf.path, "wallpapers", "style", name) end end,
    ui.tooltip { label, Icon { icons[name], size = 20, fill = on and 1 or 0,
                               color = on and style.on_secondary_container or on_variant } },
  }
end

local function controls()
  local row = {}
  for _, d in ipairs(dots) do row[#row + 1] = dot(d) end
  return Row {
    id = "controls", gap = 16, height = 52, padding = { 0, 10, 0, 20 }, radius = style.round(26), align = "center",
    background = style.container,
    shadow = style.shadow,
    on_click = function() end,
    Icon { icons.search, size = 18, color = on_variant },
    Input {
      id = "query", width = 220, size = 15, font = font,
      value = function() return query.value end,
      placeholder = "Type to search",
      -- Not focused: the picker takes the keys, so the arrows always move it.
    },
    Box { width = 1, height = 22, background = callia.alpha(on_surface, 0.12) },
    Row { gap = 4, row },
    Box { width = 1, height = 22, background = callia.alpha(on_surface, 0.12) },
    Row { gap = 2, style_button("accordion", "Accordion"), style_button("wall", "Wall"), style_button("depth", "Depth") },
  }
end

local function caption()
  local list = matches()
  local w = list[math.max(1, math.min(#list, selected.value))]
  if not w then return Box { height = 40 } end
  return Row {
    id = "caption", gap = 10, align = "center", height = 40, padding = { 0, 18 }, radius = style.round(20),
    background = style.container,
    Text { stem(w.name), font = font .. ":semibold", size = 15, color = on_surface, max_width = 420, wrap = true,
           max_lines = 1 },
    Text { selected.value .. " of " .. #list, font = font, size = 12, color = on_variant },
  }
end

-- Behind it all: the selected wallpaper, blurred and darkened.
local function backdrop()
  local list = matches()
  local w = list[math.max(1, math.min(#list, selected.value))]
  local soft_image = w and wallpaper.thumbnail(w.path, true)
  return Box {
    id = "backdrop", self = "stretch", background = style.scrim,
    enter = { opacity = 0 }, exit = { opacity = 0 },
    animate = { opacity = style.fade },
    soft_image and Image {
      soft_image, id = "soft:" .. w.path, self = "stretch", fit = "cover", opacity = 0.75,
      enter = { opacity = 0 }, exit = { opacity = 0 },
      animate = { opacity = style.fade },
    } or nil,
    Box { self = "stretch", background = callia.alpha(style.scrim, 0.5) },
  }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = -1,
  output = "focused",
  keyboard = "exclusive",
  namespace = "callia-wallpapers",
  visible = function() return open.value end,
  on_key = on_key,

  backdrop,

  -- The whole of it in the middle of the screen; a click beside it closes.
  Box {
    self = "stretch", justify = "center", align = "center",
    on_click = close,
    cursor = "default",
    Column {
      align = "center", gap = 26,
      enter = modal.enter, exit = modal.exit, animate = modal.animate,
      controls,
      function()
        local now = picker_style()
        return now == "wall" and wall() or now == "depth" and depth() or accordion()
      end,
      caption,
    },
  },
}
