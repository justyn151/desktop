-- files, the file manager, in callia (0.1 of docs/files-callia-roadmap.md):
-- one folder at a time in a list, read and watched by the fs module (C,
-- on a worker), drawn here. Run it with `callia app files [FOLDER]`.
--
--   the toolbar      back, forward and up, which widen while pressed; the
--                    folder's path as crumbs in a pill, each one a way
--                    back up; hidden files on and off
--   the list         folders first, then files, by name in natural order
--                    (file2 before file10), or by size or date: a click on
--                    a column's heading sorts by it, a second turns it
--                    round. Folders drawn as folders in their hue, files as
--                    their kind's symbol. A change to the folder shows in
--                    place: new files fade in, gone ones fade out
--   opening          a double click (or Return) opens a folder here or a
--                    file in its application
--
-- Keys: Up and Down choose, Home and End, Return opens, Backspace or
-- Alt+Left goes back, Alt+Right forward, Alt+Up up, Ctrl+H shows hidden
-- files, Ctrl+Q or Ctrl+W quits.

local ui = require "ui"
local fs = require "fs"
local fileart = require "fileart"

local ROW = 52        -- A row's height; the size steps come with the icon view (0.2).
local GAP = 2
local SIZE_W = 96     -- The size column's width.
local DATE_W = 150    -- The modified column's.
local FRESH = 1       -- A file new to a folder already shown fades in, when its row is built within this many seconds.

-- Where it starts: the folder it's given (a path or a file:// URI), else home.
local function start_path()
  local given = callia.args and callia.args[1]
  if given then
    given = given:gsub("^file://", ""):gsub("%%(%x%x)", function(h) return string.char(tonumber(h, 16)) end)
    if given:sub(1, 1) ~= "/" and given:sub(1, 1) ~= "~" then given = (os.getenv("PWD") or fs.home()) .. "/" .. given end
    local normal = fs.normal(given)
    if normal then return normal end
  end
  return fs.home()
end

local path = callia.keep("files.path", start_path())
local hidden = callia.keep("files.hidden", false)
local sort_by = callia.keep("files.sort", "name") -- name, size or modified.
local descending = callia.keep("files.descending", false)
local selected = state(nil)   -- A name in the folder shown.
local hovered = state(nil)    -- The row under the pointer, for its folder's sheets.
local back, forward = {}, {}  -- Folders, with the name chosen in each.
local remembered = {}         -- path -> the name chosen there, for going back up.
local toasts = ui.toasts()

-- Going places

local function go(to, chosen)
  to = fs.normal(to)
  if not to or to == path.value then return end
  remembered[path.value] = selected.value
  path.value = to
  selected.value = chosen or remembered[to]
end

local function visit(to, chosen)
  local from = path.value
  if fs.normal(to) == from then return end
  back[#back + 1] = from
  for i = #forward, 1, -1 do forward[i] = nil end
  go(to, chosen)
end

local function go_back()
  local to = table.remove(back)
  if not to then return end
  forward[#forward + 1] = path.value
  go(to)
end

local function go_forward()
  local to = table.remove(forward)
  if not to then return end
  back[#back + 1] = path.value
  go(to)
end

local function go_up()
  local here = path.value
  if here == "/" then return end
  -- Up chooses the folder it came out of.
  visit(fs.parent(here), here:match("([^/]+)$"))
end

local function full(name)
  return path.value == "/" and "/" .. name or path.value .. "/" .. name
end

local function open(entry)
  if entry.dir then
    visit(full(entry.name))
    return
  end
  local ok, why = fs.open(full(entry.name))
  if not ok then toasts.show("Couldn't open “" .. entry.name .. "”: " .. tostring(why), { icon = "error" }) end
end

-- The listing, as rows: fs.list's entries filtered and sorted, each
-- entry's table kept while it doesn't change, so a refresh builds again
-- only the rows that did.

local shown = { key = nil, rows = {}, listing = nil, path = nil, by_name = {} }

local function same(a, b)
  return a.size == b.size and a.mtime == b.mtime and a.mode == b.mode and a.dir == b.dir and a.link == b.link
    and a.broken == b.broken
end

local function rows()
  local here = path.value
  local generation = fs.generation(here)
  if not generation then return nil end
  local key = table.concat({ here, generation, tostring(hidden.value), sort_by.value, tostring(descending.value) }, "\0")
  if shown.key == key then return shown.rows, shown.listing end
  local listing = fs.list(here)
  local refresh = shown.path == here
  local by_name, now = {}, os.time()
  local list = {}
  for i, entry in ipairs(listing.entries) do
    local old = refresh and shown.by_name[entry.name]
    if old and same(old, entry) then
      entry = old
    else
      entry.born = (refresh and not old) and now or nil
      entry.info = fileart.info(entry)
    end
    entry.order = i
    by_name[entry.name] = entry
    if hidden.value or not entry.hidden then list[#list + 1] = entry end
  end
  local by, down = sort_by.value, descending.value
  if by == "name" then
    if down then
      -- Folders stay first; each group turns round.
      local folders, files = {}, {}
      for _, e in ipairs(list) do (e.dir and folders or files)[#(e.dir and folders or files) + 1] = e end
      list = {}
      for i = #folders, 1, -1 do list[#list + 1] = folders[i] end
      for i = #files, 1, -1 do list[#list + 1] = files[i] end
    end
  else
    local field = by == "size" and "size" or "mtime"
    table.sort(list, function(a, b)
      if a.dir ~= b.dir then return a.dir == true end
      local x, y = a[field] or 0, b[field] or 0
      if by == "size" and a.dir then x, y = 0, 0 end -- Folders by name until the sizer (0.2).
      if x ~= y then if down then return x > y else return x < y end end
      return a.order < b.order -- Ties by name, A to Z either way.
    end)
  end
  shown.key, shown.rows, shown.listing, shown.path, shown.by_name = key, list, listing, here, by_name
  return list, listing
end

local function index_of(list, name)
  if not name or not list then return nil end
  for i, e in ipairs(list) do if e.name == name then return i end end
end

-- Formats

local function size_text(entry)
  if entry.dir then return "" end
  local b = entry.size or 0
  if b < 1024 then return b .. " B" end
  local units, v, i = { "KB", "MB", "GB", "TB" }, b / 1024, 1
  while v >= 1024 and i < #units do v, i = v / 1024, i + 1 end
  return (v >= 100 and string.format("%.0f", v) or string.format("%.1f", v):gsub("%.0$", "")) .. " " .. units[i]
end

local this_year, today = os.date("%Y"), os.date("%Y-%m-%d")
local function date_text(entry)
  local t = math.floor(entry.mtime or 0)
  if t <= 0 then return "" end
  if os.date("%Y-%m-%d", t) == today then return os.date("%H:%M", t) end
  if os.date("%Y", t) == this_year then return os.date("%e %b, %H:%M", t):gsub("^ ", "") end
  return os.date("%e %b %Y", t):gsub("^ ", "")
end

-- A second click on the same row within 0.45 s.
local pending_click
local function double(key)
  if pending_click == key then pending_click = nil return true end
  pending_click = key
  callia.after(0.45, function() if pending_click == key then pending_click = nil end end)
  return false
end

-- The list

local function row(entry, i)
  local on = selected.value == entry.name
  local over = hovered.value == entry.name
  local ink = on and style.on_secondary_container or style.on_surface
  local quiet = on and callia.alpha(style.on_secondary_container, 0.72) or style.on_variant
  local fresh = entry.born and os.time() - entry.born <= FRESH
  local name = entry.name
  if entry.link then name = name .. "  →" end
  return Row {
    height = ROW, radius = style.round(math.min(24, ROW * 0.42)), padding = { 0, 12, 0, 8 }, gap = 12,
    align = "center", self = "stretch",
    background = on and style.secondary_container or style.clear,
    hovered = { background = on and style.hover(style.secondary_container, style.on_secondary_container)
                              or callia.alpha(style.on_surface, 0.06) },
    animate = { background = style.soft, position = style.quick },
    enter = fresh and { opacity = 0, translate_y = 8 } or nil,
    exit = { opacity = 0 },
    on_hover = function(inside)
      if inside then hovered.value = entry.name elseif hovered.value == entry.name then hovered.value = nil end
    end,
    on_click = function(button)
      if button ~= "left" then return end
      selected.value = entry.name
      if double("row:" .. path.value .. "/" .. entry.name) then open(entry) end
    end,
    Box { width = ROW - 12, height = ROW - 12,
      fileart.icon { info = entry.info, size = ROW - 14, selected = on, open = over } },
    Text { name, grow = 1, max_lines = 1, size = 14, font = style.font, color = entry.broken and style.danger or ink,
           weight = on and 600 or 400, opacity = entry.hidden and 0.7 or 1 },
    Row { width = SIZE_W, justify = "end", padding = { 0, 10, 0, 0 },
          Text { size_text(entry), size = 13, font = style.font, color = quiet } },
    Row { width = DATE_W, justify = "end", padding = { 0, 10, 0, 0 },
          Text { date_text(entry), size = 13, font = style.font, color = quiet } },
  }
end

local function heading(label, by, width, grow)
  local on = sort_by.value == by
  return Row {
    width = width, grow = grow, height = 32, radius = style.round(16), padding = { 0, 10 }, gap = 4, align = "center",
    justify = (by == "name") and "start" or "end", cursor = "pointer", id = "sort:" .. by,
    hovered = { background = callia.alpha(style.on_surface, 0.06) }, animate = { background = style.soft },
    on_click = function()
      if on then descending.value = not descending.value else sort_by.value, descending.value = by, false end
    end,
    Text { label, size = 12, font = style.font, weight = on and 700 or 500, color = on and style.primary or style.on_variant },
    on and Icon { descending.value and "arrow_downward" or "arrow_upward", size = 14, color = style.primary } or nil,
  }
end

local function key(entry) return entry.name end

local function list_view()
  local list, listing = rows()
  if not list then return Spacer { grow = 1 } end
  if listing.error then
    return Column { grow = 1, self = "stretch", justify = "center", align = "center",
      ui.empty { icon = "folder_off", title = "Can't open this folder", text = listing.error } }
  end
  if #list == 0 then
    local some = #listing.entries > 0
    return Column { grow = 1, self = "stretch", justify = "center", align = "center",
      ui.empty { icon = "folder_open", title = "Nothing here",
                 text = some and "Only hidden files: Ctrl+H shows them" or "This folder is empty" } }
  end
  return Scroll { id = "list:" .. path.value, grow = 1, height = 0, gap = GAP, fade = style.edge_fade,
                  items = list, row = row, row_height = ROW, key = key,
                  start = index_of(list, selected.value), follow = index_of(list, selected.value) }
end

-- The toolbar

local function nav(icon, enabled, action, id)
  local ink = enabled and style.on_surface or callia.alpha(style.on_surface, 0.3)
  return Box {
    id = id, width = 46, height = 44, radius = style.round(22), cursor = enabled and "pointer" or "default",
    hovered = enabled and { background = callia.alpha(style.on_surface, 0.08) } or nil,
    pressed = enabled and { width = 58, background = callia.alpha(style.on_surface, 0.12) } or nil,
    animate = { width = style.quick, background = style.soft },
    on_click = enabled and action or nil,
    Icon { icon, size = 22, color = ink },
  }
end

local function crumbs()
  local here = path.value
  local home = fs.home()
  local parts, at = {}, ""
  local rest = here
  if here == home or here:sub(1, #home + 1) == home .. "/" then
    parts[1] = { "Home", home, "home" }
    rest, at = here:sub(#home + 1), home
  else
    parts[1] = { "/", "/", "hard_drive" }
    at = ""
  end
  for part in rest:gmatch("[^/]+") do
    at = at .. "/" .. part
    parts[#parts + 1] = { part, at }
  end
  -- The last few, with a way to the rest through the first.
  local first = math.max(2, #parts - 4)
  local items = { gap = 2, align = "center" }
  for i, p in ipairs(parts) do
    if i == 1 or i >= first then
      local last = i == #parts
      if i > 1 then
        items[#items + 1] = Icon { i == first and first > 2 and "more_horiz" or "chevron_right", size = 18,
                                   color = style.on_variant }
      end
      items[#items + 1] = Row {
        id = "crumb:" .. p[2], height = 32, radius = style.round(16), padding = { 0, 10 }, gap = 6, align = "center",
        cursor = not last and "pointer" or nil,
        hovered = not last and { background = callia.alpha(style.on_surface, 0.08) } or nil,
        animate = { background = style.soft },
        on_click = not last and function() visit(p[2]) end or nil,
        p[3] and Icon { p[3], size = 18, color = style.primary, fill = 1 } or nil,
        Text { p[1], size = 14, font = style.font, max_lines = 1, max_width = 220,
               weight = last and 650 or 450, color = last and style.on_surface or style.on_variant },
      }
    end
  end
  return Row {
    height = 44, radius = style.round(22), background = style.container, padding = { 0, 6 }, grow = 1,
    align = "center", clip = true, Row(items),
  }
end

local function toolbar()
  return Row {
    height = 64, radius = style.round(26), background = style.container_low, padding = { 0, 10 }, gap = 8,
    align = "center", self = "stretch",
    Row { gap = 3, align = "center",
      nav("arrow_back", #back > 0 or nil, go_back, "back"),
      nav("arrow_forward", #forward > 0 or nil, go_forward, "forward"),
      nav("arrow_upward", path.value ~= "/", go_up, "up") },
    crumbs(),
    ui.icon_button { hidden.value and "visibility" or "visibility_off", id = "hidden", selected = hidden.value,
                     on_click = function() hidden.value = not hidden.value end },
  }
end

local function pane()
  return Column {
    grow = 1, self = "stretch", radius = style.round(28), background = style.container_low, clip = true,
    padding = { 8, 8, 4, 8 }, gap = 4, align = "stretch",
    Row { padding = { 0, 12, 0, 8 + ROW - 12 + 12 - 10 }, gap = 12, align = "center",
      heading("Name", "name", nil, 1), heading("Size", "size", SIZE_W), heading("Modified", "modified", DATE_W) },
    list_view,
  }
end

-- Keys on the list.
local function move(by)
  local list = rows()
  if not list or #list == 0 then return end
  local i = index_of(list, selected.value)
  if by == "home" then i = 1
  elseif by == "end" then i = #list
  elseif not i then i = by > 0 and 1 or #list
  else i = math.max(1, math.min(#list, i + by)) end
  selected.value = list[i].name
end

local function open_selected()
  local list = rows()
  local i = list and index_of(list, selected.value)
  if i then open(list[i]) end
end

return Window {
  title = function()
    local here = path.value
    return (here == "/" and "/" or here:match("([^/]+)$")) .. " — Files"
  end,
  app_id = "callia.files",
  size = { 1100, 700 },
  min_size = { 560, 380 },
  on_key = ui.keys {
    ["ctrl+q"] = callia.quit, ["ctrl+w"] = callia.quit,
    ["ctrl+h"] = function() hidden.value = not hidden.value end,
    BackSpace = go_back, ["alt+Left"] = go_back, ["alt+Right"] = go_forward, ["alt+Up"] = go_up,
    Up = function() move(-1) end, Down = function() move(1) end,
    Page_Up = function() move(-10) end, Page_Down = function() move(10) end,
    Home = function() move("home") end, End = function() move("end") end,
    Return = open_selected,
    Escape = function() if selected.value then selected.value = nil else return false end end,
  },

  Box { self = "stretch",
    Column {
      self = "stretch", background = style.window, align = "stretch", gap = 12, padding = 12,
      toolbar,
      pane,
    },
    toasts.view(),
  },
}
