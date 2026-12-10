-- files, the file manager, in callia (docs/files-callia-roadmap.md, 0.2):
-- folders read and watched by the fs module (C, on workers), drawn here.
-- Run it with `callia app files [FOLDER]`.
--
--   the sidebar      places, bookmarks and drives (how full each is); drag
--                    its edge to resize it, narrow to a rail of icons; F9
--                    hides it
--   tabs             Ctrl+T, Ctrl+W, Ctrl+Tab, Alt+1 … 9, a middle click
--                    closes one; the active tab joins the toolbar
--   the toolbar      back, forward and up; the path as crumbs (a click
--                    on the empty part, or Ctrl+L, types a path, with the
--                    folders there suggested); search in the folder (Ctrl+F);
--                    list or icons (Ctrl+1, Ctrl+2); split; details
--   the views        a list with name, size and modified (folders' sizes
--                    counted in the background), or icons with thumbnails
--                    of images; Ctrl+plus, Ctrl+minus and Ctrl+wheel zoom,
--                    crossing from one view to the other at the ends; each
--                    folder keeps the view it was switched to
--   filters          chips for the kinds of file a folder holds
--   split            F3: two folders side by side in a tab, each with its
--                    own history; the swap button trades them
--   details          Alt+Enter: a panel of what's selected (or the folder)
--
-- The settings and what it remembers are the C files' (lib/files/store.lua).

local ui = require "ui"
local fs = require "fs"
local fileart = require "fileart"
local store = require "files.store"
local places = require "files.places"

local GAP = 2
local SIZE_W = 96
local DATE_W = 150
local FRESH = 1
local RAIL = 76          -- The sidebar narrowed to icons.
local DETAILS_W = 352
local LIST_ROW = 52      -- A list row at zoom 1.

local home = fs.home()
local host = (function()
  local f = io.open("/etc/hostname")
  local name = f and f:read("l")
  if f then f:close() end
  return name or "localhost"
end)()

-- Settings

local hidden = state(store.config("view", "hidden", false))
local sort_by = state((function()
  local s = (store.get("sort", nil) or store.config("view", "sort", "name")):lower()
  return (s == "size" or s == "modified") and s or "name"
end)())
local descending = state(store.flag("sort_reverse", false))
local folders_first = store.config("view", "directories_first", true)
local single_click = store.config("view", "click", "double") == "single"
local thumbnails_on = store.config("thumbnails", "enable", true)
local sidebar_w = state(math.max(RAIL, math.min(420, tonumber(store.get("sidebar", "")) or 240)))
local show_sidebar = state(store.flag("show_sidebar", true))
local list_zoom = state(store.zoom("list_zoom", store.list_zooms, 3))
local icon_zoom = state(store.zoom("icon_size", store.icon_sizes, 4))
local details_open = state(false)
local mods_held = {} -- The modifiers held, from on_mods: a click with Ctrl or Shift.
local toasts = ui.toasts()
local hovered = state(nil) -- "pane:name" under the pointer.

-- Panes and tabs

local function start_path()
  local given = callia.args and callia.args[1]
  if given then
    given = given:gsub("^file://", ""):gsub("%%(%x%x)", function(h) return string.char(tonumber(h, 16)) end)
    if given:sub(1, 1) ~= "/" and given:sub(1, 1) ~= "~" then given = (os.getenv("PWD") or home) .. "/" .. given end
    local normal = fs.normal(given)
    if normal then return normal end
  end
  return home
end

local serial = 0
local function new_pane(path)
  serial = serial + 1
  -- selected is the cursor (what the keys move and the details show),
  -- chosen the set of names selected, anchor where a Shift range starts.
  return { id = serial, path = state(path), back = {}, forward = {}, remembered = {}, selected = state(nil),
           chosen = state({}), anchor = nil, band = state(nil),
           search = state(nil), kind = state(nil), editing = state(nil) }
end

local function new_tab(path)
  return { panes = { new_pane(path) }, active = state(1) }
end

local tabs = state({ new_tab(start_path()) })
local tab_at = state(1)

local function tab() return tabs.value[tab_at.value] or tabs.value[1] end
local function pane() local t = tab() return t.panes[t.active.value] or t.panes[1] end
local function rebuild() tabs.value = { table.unpack(tabs.value) } end

-- Going places, in a pane

local function go(p, to, chosen)
  to = fs.normal(to)
  if not to or to == p.path.value then return end
  p.remembered[p.path.value] = p.selected.value
  p.path.value = to
  p.selected.value = chosen or p.remembered[to]
  -- The folder come up from is chosen, so the keys go on from it.
  p.chosen.value = chosen and { [chosen] = true } or {}
  p.anchor = p.selected.value
  p.search.value = nil
  p.kind.value = nil
end

local function visit(p, to, chosen)
  if fs.normal(to) == p.path.value then return end
  p.back[#p.back + 1] = p.path.value
  for i = #p.forward, 1, -1 do p.forward[i] = nil end
  go(p, to, chosen)
end

local function go_back(p)
  local to = table.remove(p.back)
  if not to then return end
  p.forward[#p.forward + 1] = p.path.value
  go(p, to)
end

local function go_forward(p)
  local to = table.remove(p.forward)
  if not to then return end
  p.back[#p.back + 1] = p.path.value
  go(p, to)
end

local function go_up(p)
  local here = p.path.value
  if here == "/" then return end
  visit(p, fs.parent(here), here:match("([^/]+)$"))
end

local function join(folder, name) return folder == "/" and "/" .. name or folder .. "/" .. name end

local function open(p, entry)
  if entry.dir then
    visit(p, join(p.path.value, entry.name))
    return
  end
  local ok, why = fs.open(join(p.path.value, entry.name))
  if not ok then toasts.show("Couldn't open “" .. entry.name .. "”: " .. tostring(why), { icon = "error" }) end
end

-- Tabs

local function open_tab(path)
  local copy = { table.unpack(tabs.value) }
  copy[#copy + 1] = new_tab(path or pane().path.value)
  tabs.value = copy
  tab_at.value = #copy
end

local function close_tab(i)
  local list = tabs.value
  if #list <= 1 then callia.quit() return end
  local copy = {}
  for k, t in ipairs(list) do if k ~= i then copy[#copy + 1] = t end end
  tabs.value = copy
  if tab_at.value > i or tab_at.value > #copy then tab_at.value = math.max(1, tab_at.value - 1) end
end

local function cycle_tab(by)
  local n = #tabs.value
  tab_at.value = (tab_at.value - 1 + by) % n + 1
end

-- Split

local function toggle_split()
  local t = tab()
  if #t.panes == 2 then
    t.panes = { t.panes[t.active.value] }
    t.active.value = 1
  else
    t.panes = { t.panes[1], new_pane(t.panes[1].path.value) }
    t.active.value = 2
  end
  rebuild()
end

local function swap_panes()
  local t = tab()
  if #t.panes ~= 2 then return end
  t.panes = { t.panes[2], t.panes[1] }
  t.active.value = t.active.value == 1 and 2 or 1
  rebuild()
end

-- Views and zoom

local view_serial = state(0) -- Bumped when a folder's view changes.
local function view_of(p)
  local _ = view_serial.value
  return store.view(p.path.value)
end

local function set_view(p, view)
  if store.view(p.path.value) == view then return end
  store.set_view(p.path.value, view)
  view_serial.value = view_serial.value + 1
end

-- One scale: past the biggest list, the smallest icons; back the same way.
local function zoom(p, by)
  local view = view_of(p)
  if by == 0 then
    if view == "list" then list_zoom.value = 3 else icon_zoom.value = 4 end
  elseif view == "list" then
    local z = list_zoom.value + by
    if z > #store.list_zooms then set_view(p, "icons") icon_zoom.value = 1
    else list_zoom.value = math.max(1, z) end
  else
    local z = icon_zoom.value + by
    if z < 1 then set_view(p, "list") list_zoom.value = #store.list_zooms
    else icon_zoom.value = math.min(#store.icon_sizes, z) end
  end
  store.set("list_zoom", store.list_zooms[list_zoom.value])
  store.set("icon_size", store.icon_sizes[icon_zoom.value])
end

local function row_height() return math.floor(LIST_ROW * store.list_zooms[list_zoom.value] + 0.5) end
local function icon_size() return store.icon_sizes[icon_zoom.value] end

-- Kinds of file, for the filter chips.
local groups = {
  { "folders", "Folders", "folder" }, { "images", "Images", "image" }, { "videos", "Videos", "movie" },
  { "audio", "Audio", "music_note" }, { "documents", "Documents", "description" }, { "code", "Code", "code" },
  { "archives", "Archives", "folder_zip" }, { "other", "Other", "draft" },
}
local group_of = {
  folder = "folders", image = "images", vector = "images", video = "videos", audio = "audio",
  pdf = "documents", doc = "documents", sheet = "documents", slides = "documents", text = "documents",
  markdown = "documents", ebook = "documents", code = "code", archive = "archives", iso = "archives",
}

-- The listing as rows: fs.list's entries filtered and sorted, each entry's
-- table kept while it doesn't change, so a refresh builds again only the
-- rows that did. Per pane.

local shown = {}

local function same(a, b)
  return a.size == b.size and a.mtime == b.mtime and a.mode == b.mode and a.dir == b.dir and a.link == b.link
    and a.broken == b.broken
end

local function folder_bytes(p, e)
  local s = e.dir and fs.size(join(p.path.value, e.name))
  return s and s.bytes
end

local function rows(p)
  local here = p.path.value
  local generation = fs.generation(here)
  if not generation then return nil end
  local search = p.search.value and p.search.value:lower() or ""
  local kind = p.kind.value or ""
  local s = shown[p.id] or {}
  shown[p.id] = s
  local key = table.concat({ here, generation, tostring(hidden.value), sort_by.value, tostring(descending.value),
                             search, kind }, "\0")
  -- Sorted by size, folders move as their sizes come in: each read counts.
  local sizes = ""
  if sort_by.value == "size" and s.list then
    local known = 0
    for _, e in ipairs(s.list) do if e.dir and folder_bytes(p, e) then known = known + 1 end end
    sizes = tostring(known)
  end
  key = key .. "\0" .. sizes
  if s.key == key then return s.list, s.listing, s.kinds end
  local listing = fs.list(here)
  local refresh = s.path == here
  local by_name, now = {}, os.time()
  local list, kinds = {}, {}
  for i, entry in ipairs(listing.entries) do
    local old = refresh and s.by_name and s.by_name[entry.name]
    if old and same(old, entry) then
      entry = old
    else
      entry.born = (refresh and not old) and now or nil
      entry.info = fileart.info(entry)
      entry.group = group_of[entry.info.kind] or "other"
      entry.lower = entry.name:lower()
    end
    entry.order = i
    by_name[entry.name] = entry
    if hidden.value or not entry.hidden then
      if search == "" or entry.lower:find(search, 1, true) then
        kinds[entry.group] = (kinds[entry.group] or 0) + 1
        if kind == "" or entry.group == kind then list[#list + 1] = entry end
      end
    end
  end
  local by, down = sort_by.value, descending.value
  local function value(e)
    if by == "size" then return e.dir and (folder_bytes(p, e) or -1) or e.size or 0 end
    return e.mtime or 0
  end
  table.sort(list, function(a, b)
    if folders_first and a.dir ~= b.dir then return a.dir == true end
    if by ~= "name" then
      local x, y = value(a), value(b)
      if x ~= y then if down then return x > y else return x < y end end
      return a.order < b.order -- Ties by name, A to Z either way.
    end
    if down then return a.order > b.order end
    return a.order < b.order
  end)
  if sort_by.value == "size" then
    local known = 0
    for _, e in ipairs(list) do if e.dir and folder_bytes(p, e) then known = known + 1 end end
    key = key:gsub("\0[^\0]*$", "\0" .. known)
  end
  s.key, s.list, s.listing, s.path, s.by_name, s.kinds = key, list, listing, here, by_name, kinds
  return list, listing, kinds
end

local function index_of(list, name)
  if not name or not list then return nil end
  for i, e in ipairs(list) do if e.name == name then return i end end
end

-- Formats

local function bytes_text(b)
  if not b then return "" end
  if b < 1024 then return b .. " B" end
  local units, v, i = { "KB", "MB", "GB", "TB" }, b / 1024, 1
  while v >= 1024 and i < #units do v, i = v / 1024, i + 1 end
  return (v >= 100 and string.format("%.0f", v) or (string.format("%.1f", v):gsub("%.0$", ""))) .. " " .. units[i]
end

local this_year, today = os.date("%Y"), os.date("%Y-%m-%d")
local function date_text(t)
  t = math.floor(t or 0)
  if t <= 0 then return "" end
  if os.date("%Y-%m-%d", t) == today then return os.date("%H:%M", t) end
  if os.date("%Y", t) == this_year then return (os.date("%e %b, %H:%M", t):gsub("^ ", "")) end
  return (os.date("%e %b %Y", t):gsub("^ ", ""))
end

local function full_date(t)
  t = math.floor(t or 0)
  if t <= 0 then return "" end
  return (os.date("%e %B %Y, %H:%M", t):gsub("^ ", ""))
end

local function permissions(mode)
  local out = {}
  for shift = 6, 0, -3 do
    local bits = (mode >> shift) & 7
    out[#out + 1] = ((bits & 4) ~= 0 and "r" or "-") .. ((bits & 2) ~= 0 and "w" or "-") .. ((bits & 1) ~= 0 and "x" or "-")
  end
  return table.concat(out) .. string.format(" (%o)", mode & 511)
end

local function tilde(path)
  if path == home then return "~" end
  if path:sub(1, #home + 1) == home .. "/" then return "~" .. path:sub(#home + 1) end
  return path
end

-- A second click on the same thing within 0.45 s.
local pending_click
local function double(key)
  if pending_click == key then pending_click = nil return true end
  pending_click = key
  callia.after(0.45, function() if pending_click == key then pending_click = nil end end)
  return false
end

-- Selecting: the chosen set, kept as a new table each time it changes.

local function chosen_entries(p)
  local list = rows(p)
  local out, set = {}, p.chosen.value
  if not list or not next(set) then return out end
  for _, e in ipairs(list) do if set[e.name] then out[#out + 1] = e end end
  return out
end

local function choose(p, set, cursor)
  p.chosen.value = set
  if cursor then p.selected.value = cursor end
end

local function choose_one(p, name)
  choose(p, name and { [name] = true } or {}, name)
  p.anchor = name
end

-- From the anchor to name, in the order shown; added to base.
local function choose_range(p, name, base)
  local list = rows(p) or {}
  local a, b = index_of(list, p.anchor or name), index_of(list, name)
  if not a or not b then choose_one(p, name) return end
  local set = {}
  for k in pairs(base or {}) do set[k] = true end
  for i = math.min(a, b), math.max(a, b) do set[list[i].name] = true end
  choose(p, set, name)
end

local function choose_all(p)
  local set = {}
  for _, e in ipairs(rows(p) or {}) do set[e.name] = true end
  choose(p, set)
end

local function activate(p)
  local t = tab()
  for i, q in ipairs(t.panes) do if q == p and t.active.value ~= i then t.active.value = i end end
end

local open_menu -- The right-click menu, below.
local band_drag, band_view, click_empty, selection_bar -- The view's, below.

local function click_entry(p, entry, button)
  if button == "middle" and entry.dir then open_tab(join(p.path.value, entry.name)) return end
  if button == "back" then go_back(p) return end
  if button == "forward" then go_forward(p) return end
  activate(p)
  if button == "right" then
    -- On something not chosen, that alone; on the chosen, all of them.
    if not p.chosen.value[entry.name] then choose_one(p, entry.name) else p.selected.value = entry.name end
    open_menu(p, "entries")
    return
  end
  if button ~= "left" then return end
  if mods_held.ctrl then
    local set = {}
    for k in pairs(p.chosen.value) do set[k] = true end
    set[entry.name] = not set[entry.name] or nil
    choose(p, set, entry.name)
    p.anchor = entry.name
    return
  end
  if mods_held.shift then choose_range(p, entry.name) return end
  choose_one(p, entry.name)
  if single_click or double("entry:" .. p.id .. ":" .. p.path.value .. "/" .. entry.name) then open(p, entry) end
end

local function hover_handler(p, entry)
  local key = p.id .. ":" .. entry.name
  return function(inside)
    if inside then hovered.value = key elseif hovered.value == key then hovered.value = nil end
  end
end

-- The art of an entry: a thumbnail for an image, when there's one.
local function art(p, entry, size, on, over)
  if thumbnails_on and entry.info.kind == "image" and not entry.dir and size >= 32 then
    local name = fs.thumbnail(join(p.path.value, entry.name), size * 2, entry.mtime)
    if name then
      return Image { name, fit = "cover", width = size, height = size,
                     radius = on and size / 2 or style.round(math.floor(size * 0.2 + 0.5)),
                     animate = { radius = style.morph or nil } }
    end
  end
  return fileart.icon { info = entry.info, size = size, selected = on, open = over }
end

-- The list

local function list_row(item)
  local p, entry = item.pane, item.entry
  local h = row_height()
  local on = p.chosen.value[entry.name] == true
  local over = hovered.value == p.id .. ":" .. entry.name
  local ink = on and style.on_secondary_container or style.on_surface
  local quiet = on and callia.alpha(style.on_secondary_container, 0.72) or style.on_variant
  local fresh = entry.born and os.time() - entry.born <= FRESH
  local name = entry.link and entry.name .. "  →" or entry.name
  local size = entry.dir and bytes_text(folder_bytes(p, entry)) or bytes_text(entry.size)
  return Row {
    height = h, radius = style.round(math.min(24, h * 0.42)), padding = { 0, 12, 0, 8 }, gap = 12,
    align = "center", self = "stretch",
    background = on and style.secondary_container or style.clear,
    hovered = { background = on and style.hover(style.secondary_container, style.on_secondary_container)
                              or callia.alpha(style.on_surface, 0.06) },
    animate = { background = style.soft, position = style.quick },
    enter = fresh and { opacity = 0, translate_y = 8 } or nil,
    exit = { opacity = 0 },
    on_hover = hover_handler(p, entry),
    on_click = function(button) click_entry(p, entry, button) end,
    Box { width = h - 12, height = h - 12, art(p, entry, h - 14, on, over) },
    Text { name, grow = 1, max_lines = 1, size = h >= 52 and 14 or 13, font = style.font,
           color = entry.broken and style.danger or ink, weight = on and 600 or 400, opacity = entry.hidden and 0.7 or 1 },
    Row { width = SIZE_W, justify = "end", padding = { 0, 10, 0, 0 },
          Text { size, size = 13, font = style.font, color = quiet } },
    Row { width = DATE_W, justify = "end", padding = { 0, 10, 0, 0 },
          Text { date_text(entry.mtime), size = 13, font = style.font, color = quiet } },
  }
end

-- Sort by that; by what it's sorted already, the other way round.
local function set_sort(by, down)
  if down == nil then down = sort_by.value == by and not descending.value or false end
  sort_by.value, descending.value = by, down
  store.set("sort", by == "modified" and "Modified" or by == "size" and "Size" or "Name")
  store.set("sort_reverse", down)
end

local function heading(label, by, width, grow)
  local on = sort_by.value == by
  return Row {
    width = width, grow = grow, height = 32, radius = style.round(16), padding = { 0, 10 }, gap = 4, align = "center",
    justify = (by == "name") and "start" or "end", cursor = "pointer", id = "sort:" .. by,
    hovered = { background = callia.alpha(style.on_surface, 0.06) }, animate = { background = style.soft },
    on_click = function() set_sort(by) end,
    Text { label, size = 12, font = style.font, weight = on and 700 or 500, color = on and style.primary or style.on_variant },
    on and Icon { descending.value and "arrow_downward" or "arrow_upward", size = 14, color = style.primary } or nil,
  }
end

-- The icon view: rows of tiles, as many across as fit.

local function pill(text)
  return Row { height = 22, padding = { 0, 7 }, radius = 11, align = "center",
               background = callia.alpha(style.inverse, 0.62),
    Text { text, size = 10, weight = 700, font = style.font, color = style.on_inverse } }
end

local function tile(p, entry, size, width, height)
  local on = p.chosen.value[entry.name] == true
  local over = hovered.value == p.id .. ":" .. entry.name
  local fresh = entry.born and os.time() - entry.born <= FRESH
  local image = thumbnails_on and entry.info.kind == "image"
  local extension = not entry.dir and entry.name:match("%.([^.]+)$")
  return Column {
    width = width, height = height, radius = style.round(math.floor(size * 0.18 + 10)), padding = { 10, 8, 8, 8 },
    gap = 6, align = "center",
    background = on and style.secondary_container or style.clear,
    hovered = { background = on and style.hover(style.secondary_container, style.on_secondary_container)
                              or callia.alpha(style.on_surface, 0.06) },
    animate = { background = style.soft },
    enter = fresh and { opacity = 0, scale = 0.9 } or nil,
    exit = { opacity = 0, scale = 0.9 },
    on_hover = hover_handler(p, entry),
    on_click = function(button) click_entry(p, entry, button) end,
    Stack { width = size, height = size, align = "center",
      art(p, entry, size, false, over),
      -- The extension and size over an image's thumbnail.
      (image and size >= 96 and extension) and Box { self = "stretch", align = "end", justify = "start",
        Row { gap = 4, padding = { 0, 0, 6, 6 }, pill(extension:upper()), pill(bytes_text(entry.size)) } } or nil,
    },
    Text { entry.name, max_lines = 2, wrap = true, width = width - 16, size = size >= 96 and 13 or 12,
           font = style.font, weight = on and 600 or 450,
           color = entry.broken and style.danger or on and style.on_secondary_container or style.on_surface,
           opacity = entry.hidden and 0.7 or 1 },
  }
end

local function grid_row(item)
  local cells = { gap = 8, height = item.height, self = "stretch", align = "start" }
  for _, entry in ipairs(item.entries) do
    cells[#cells + 1] = tile(item.pane, entry, item.size, item.width, item.height)
  end
  return Row(cells)
end

-- The pane's width, from the window's, for the icon view's columns.
local function pane_width()
  local w = (screen.width or 1200) - 24
  if show_sidebar.value then w = w - (sidebar_w.value < 160 and RAIL or sidebar_w.value) - 12 end
  if details_open.value then w = w - DETAILS_W - 12 end
  if #tab().panes == 2 then w = (w - 12) / 2 end
  return w - 16
end

local grids = {}
local function grid_items(p, list)
  local size = icon_size()
  local width = size + 40
  local height = 10 + size + 6 + 36 + 8
  local columns = math.max(1, math.floor((pane_width() + 8) / (width + 8)))
  local g = grids[p.id]
  if g and g.list == list and g.columns == columns and g.size == size then return g.items, columns end
  local items = {}
  for i = 1, #list, columns do
    local chunk = {}
    for k = i, math.min(#list, i + columns - 1) do chunk[#chunk + 1] = list[k] end
    -- The same row's table while its entries are the same.
    local old = g and g.items[#items + 1]
    local same_row = old and #old.entries == #chunk and old.size == size
    if same_row then for k, e in ipairs(chunk) do if old.entries[k] ~= e then same_row = false break end end end
    items[#items + 1] = same_row and old or { pane = p, entries = chunk, size = size, width = width, height = height,
                                              key = chunk[1].name }
  end
  grids[p.id] = { list = list, columns = columns, size = size, items = items }
  return items, columns
end

local function list_key(item) return item.entry.name end
local function grid_key(item) return item.key end

local list_items = {}
local function rows_of(p, list)
  local c = list_items[p.id]
  if c and c.list == list then return c.items end
  local old = {}
  if c then for _, it in ipairs(c.items) do old[it.entry] = it end end
  local items = {}
  for i, e in ipairs(list) do items[i] = old[e] or { pane = p, entry = e } end
  list_items[p.id] = { list = list, items = items }
  return items
end

local function folder_view(p)
  return function()
    local list, listing = rows(p)
    if not list then return Spacer { grow = 1 } end
    if listing.error then
      return Column { grow = 1, self = "stretch", justify = "center", align = "center",
        ui.empty { icon = "folder_off", title = "Can't open this folder", text = listing.error } }
    end
    if #list == 0 then
      local searching = p.search.value and p.search.value ~= ""
      local why = searching and ("Nothing here matches “" .. p.search.value .. "”")
                  or #listing.entries > 0 and "Only hidden files: Ctrl+H shows them" or "This folder is empty"
      return Column { grow = 1, self = "stretch", justify = "center", align = "center",
        ui.empty { icon = searching and "search_off" or "folder_open", title = "Nothing here", text = why } }
    end
    local selected = index_of(list, p.selected.value)
    if view_of(p) == "icons" then
      local items, columns = grid_items(p, list)
      local at = selected and math.floor((selected - 1) / columns) + 1
      return Scroll { id = "grid:" .. p.id .. ":" .. p.path.value, grow = 1, height = 0, gap = 8, fade = style.edge_fade,
                      items = items, row = grid_row, row_height = items[1].height, key = grid_key,
                      start = at, follow = at }
    end
    return Scroll { id = "list:" .. p.id .. ":" .. p.path.value, grow = 1, height = 0, gap = GAP, fade = style.edge_fade,
                    items = rows_of(p, list), row = list_row, row_height = row_height(), key = list_key,
                    start = selected, follow = selected }
  end
end

-- The filter chips: the kinds a folder holds, when there's more than one.
local function chips(p)
  return function()
    local list, _, kinds = rows(p)
    if not list or not kinds then return nil end
    local count = 0
    for _ in pairs(kinds) do count = count + 1 end
    if count < 2 and not p.kind.value then return nil end
    local row = { gap = 8, padding = { 2, 4, 6, 4 }, align = "center", self = "stretch", clip = true }
    row[#row + 1] = ui.chip { "All", kind = "filter", selected = not p.kind.value, id = "kind:" .. p.id .. ":all",
                              on_click = function() p.kind.value = nil end }
    for _, g in ipairs(groups) do
      if kinds[g[1]] or p.kind.value == g[1] then
        row[#row + 1] = ui.chip { g[2], kind = "filter", icon = g[3], count = kinds[g[1]],
                                  id = "kind:" .. p.id .. ":" .. g[1], selected = p.kind.value == g[1],
                                  on_click = function() p.kind.value = p.kind.value ~= g[1] and g[1] or nil end }
      end
    end
    return Row(row)
  end
end

-- New: a folder or a file, chosen once it's there.
local function make(p, kind)
  local name, why = fs.make(p.path.value, kind == "folder" and "New folder" or "New file", kind)
  if not name then toasts.show("Couldn't make it: " .. tostring(why), { icon = "error" }) return end
  p.search.value, p.kind.value = nil, nil
  choose_one(p, name)
end

local new_open = state(nil) -- The pane whose New menu is open.
local function new_button(p)
  -- The menu's open state, as ui.menu reads and closes it: this pane's.
  local open = setmetatable({}, {
    __index = function(_, k) if k == "value" then return new_open.value == p.id end end,
    __newindex = function(_, k, v) if k == "value" then new_open.value = v and p.id or nil end end,
  })
  return Box { self = "stretch", align = "end", justify = "end", padding = { 0, 16, 16, 0 },
    Box {
      ui.fab { "add", label = "New", id = "new:" .. p.id, on_click = function() new_open.value = p.id end },
      ui.menu { open = open, place = "above", width = 200, id = "newmenu:" .. p.id,
        { "New folder", icon = "create_new_folder", on_click = function() make(p, "folder") end },
        { "New file", icon = "note_add", on_click = function() make(p, "file") end } },
    },
  }
end

-- The rubber band: a drag from empty space chooses what it covers (with
-- Ctrl, added to what was chosen). In the Scroll's content, so the list
-- may scroll under it.

local function scroll_id(p)
  return (view_of(p) == "icons" and "grid:" or "list:") .. p.id .. ":" .. p.path.value
end

-- What [x0, x1] by [y0, y1] (the content's pixels) covers.
local function covered(p, x0, y0, x1, y1)
  local list = rows(p) or {}
  local set = {}
  if view_of(p) == "icons" then
    local _, columns = grid_items(p, list)
    local g = grids[p.id]
    local item = g and g.items[1]
    if not item then return set end
    local px, py = item.width + 8, item.height + 8
    for i, e in ipairs(list) do
      local x, y = ((i - 1) % columns) * px, math.floor((i - 1) / columns) * py
      if x < x1 and x + item.width > x0 and y < y1 and y + item.height > y0 then set[e.name] = true end
    end
  else
    local h = row_height()
    local pitch = h + GAP
    for i, e in ipairs(list) do
      local y = (i - 1) * pitch
      if y < y1 and y + h > y0 then set[e.name] = true end
    end
  end
  return set
end

local dragged = {} -- Panes whose last press on empty space was a drag: no click after it.

band_drag = function(p)
  local start
  return function(fx, fy, phase)
    local b, sb = callia.bounds("view:" .. p.id), callia.bounds(scroll_id(p))
    if not b then return end
    local scroll, dy = sb and sb.scroll or 0, sb and sb.y - b.y or 0
    local x = math.max(0, math.min(b.width, fx * b.width))
    local y = math.max(0, math.min(b.height, fy * b.height)) - dy + scroll
    if phase == "start" then
      activate(p)
      local base = {}
      if mods_held.ctrl or mods_held.shift then for k in pairs(p.chosen.value) do base[k] = true end end
      start = { x = x, y = y, base = base }
      dragged[p.id] = false
      return
    end
    if not start then return end
    if phase == "end" then
      start = nil
      p.band.value = nil
      return
    end
    if not dragged[p.id] and math.abs(x - start.x) + math.abs(y - start.y) < 4 then return end
    dragged[p.id] = true
    local x0, x1 = math.min(start.x, x), math.max(start.x, x)
    local y0, y1 = math.min(start.y, y), math.max(start.y, y)
    local set = covered(p, x0, y0, x1, y1)
    for k in pairs(start.base) do set[k] = true end
    p.chosen.value = set
    p.band.value = { x = x0, y = y0 - scroll + dy, width = x1 - x0, height = y1 - y0 }
  end
end

band_view = function(p)
  return function()
    local b = p.band.value
    if not b then return nil end
    return Column { self = "stretch", align = "start", justify = "start",
      Box { width = math.max(1, b.width), height = math.max(1, b.height), translate_x = b.x, translate_y = b.y,
            radius = style.round(8), background = callia.alpha(style.primary, 0.14),
            border = 1, border_color = callia.alpha(style.primary, 0.7) } }
  end
end

click_empty = function(p, button)
  if button == "back" then go_back(p) return end
  if button == "forward" then go_forward(p) return end
  activate(p)
  if button == "right" then
    choose_one(p, nil)
    open_menu(p, "folder")
    return
  end
  if button == "left" and not dragged[p.id] then choose_one(p, nil) end
  dragged[p.id] = false
end

local function pane_header(t, i, p)
  local active = t.active.value == i
  local here = p.path.value
  local name = here == "/" and "/" or here == home and "Home" or here:match("([^/]+)$")
  return Row { height = 48, padding = { 0, 6, 0, 8 }, gap = 8, align = "center", self = "stretch",
    Row { height = 32, padding = { 0, 12 }, gap = 6, align = "center", max_width = 260,
          radius = style.round(active and 12 or 16),
          background = active and style.secondary_container or style.container,
          animate = { radius = style.morph or style.quick, background = style.soft },
      Icon { "folder", size = 16, fill = 1, color = active and style.on_secondary_container or style.on_variant },
      Text { name, size = 13, weight = 600, max_lines = 1, font = style.font,
             color = active and style.on_secondary_container or style.on_surface } },
    Row { grow = 1, width = 0, clip = true,
      Text { tilde(here), size = 12, max_lines = 1, font = style.font, color = style.on_variant } },
    active and Text { "FOCUSED", size = 10, weight = 700, font = style.font, color = style.primary } or nil,
    ui.tooltip { "Swap the panes", id = "swap:" .. p.id,
      ui.icon_button { i == 1 and "arrow_forward" or "arrow_back", size = 32, id = "swap:" .. p.id,
                       on_click = swap_panes } },
    ui.icon_button { "close", size = 32, id = "closepane:" .. p.id, on_click = function()
      t.active.value = i == 1 and 2 or 1
      toggle_split()
    end },
  }
end

local function pane_view(t, i, p)
  local split = #t.panes == 2
  return Column {
    grow = 1, width = 0, self = "stretch", radius = style.round(28), background = style.container_low, clip = true,
    padding = { split and 0 or 8, 8, 4, 8 }, gap = 4, align = "stretch",
    on_press = function() if t.active.value ~= i then t.active.value = i end end,
    on_scroll = function(down)
      if mods_held.ctrl then t.active.value = i zoom(p, down > 0 and -1 or 1) end
    end,
    split and pane_header(t, i, p) or nil,
    chips(p),
    function()
      if view_of(p) ~= "list" then return nil end
      local h = row_height()
      return Row { padding = { 0, 12, 0, 8 + (h - 12) + 12 - 10 }, gap = 12, align = "center",
        heading("Name", "name", nil, 1), heading("Size", "size", SIZE_W), heading("Modified", "modified", DATE_W) }
    end,
    Stack { grow = 1, self = "stretch", align = "stretch",
      Column { id = "view:" .. p.id, self = "stretch", align = "stretch",
               on_drag = band_drag(p), on_click = function(button) click_empty(p, button) end,
        folder_view(p) },
      band_view(p),
      function()
        -- A narrow pane: the selection bar takes the bottom alone.
        if next(p.chosen.value) and pane_width() < 800 then return nil end
        return new_button(p)
      end,
      selection_bar(p),
    },
  }
end

-- The details panel

local function info_row(label, value, on_click)
  if not value or value == "" then return nil end
  return Row { gap = 12, align = "start", self = "stretch", padding = { 4, 0 },
    Text { label, width = 96, size = 12, font = style.font, color = style.on_variant },
    Box { grow = 1, align = "start", cursor = on_click and "pointer" or nil, on_click = on_click,
      Text { value, wrap = true, width = DETAILS_W - 40 - 96 - 12, size = 13, font = style.font,
             color = on_click and style.primary or style.on_surface } },
  }
end

-- Several chosen: how many of what, and how big together.
local function details_of_several(p, entries)
  local folders, files, bytes, counting = 0, 0, 0, false
  for _, e in ipairs(entries) do
    if e.dir then
      folders = folders + 1
      local b = folder_bytes(p, e)
      if b then bytes = bytes + b else counting = true end
    else
      files = files + 1
      bytes = bytes + (e.size or 0)
    end
  end
  local parts = {}
  if folders > 0 then parts[#parts + 1] = folders .. (folders == 1 and " folder" or " folders") end
  if files > 0 then parts[#parts + 1] = files .. (files == 1 and " file" or " files") end
  local names = {}
  for i, e in ipairs(entries) do
    if i > 8 then names[#names + 1] = "and " .. (#entries - 8) .. " more" break end
    names[#names + 1] = e.name
  end
  local stack = { width = 200, height = 150, self = "center" }
  for i = math.min(3, #entries), 1, -1 do
    -- The first three, fanned out.
    stack[#stack + 1] = Box { translate_x = (i - 2) * 34, translate_y = (i - 1) * -6, rotation = (i - 2) * 8,
      art(p, entries[i], 96, false, false) }
  end
  return Column {
    width = DETAILS_W, self = "stretch", radius = style.round(28), background = style.container_low, clip = true,
    enter = { opacity = 0, translate_x = 40 }, exit = { opacity = 0, translate_x = 40 },
    animate = { opacity = style.fade, translate_x = style.slide },
    Row { height = 56, padding = { 0, 8, 0, 20 }, align = "center",
      Text { "Details", grow = 1, size = 16, weight = 600, font = style.font, color = style.on_surface },
      ui.icon_button { "close", size = 36, id = "details:close", on_click = function() details_open.value = false end } },
    Scroll { grow = 1, height = 0, fade = style.edge_fade,
      Column { padding = { 0, 20, 20, 20 }, gap = 14, align = "stretch",
        Box(stack),
        Column { gap = 2, align = "start",
          Text { #entries .. " items", size = 18, weight = 600, font = style.font, color = style.on_surface },
          Text { table.concat(parts, ", "), size = 13, font = style.font, color = style.on_variant } },
        Column { gap = 0, align = "stretch",
          info_row("Size", bytes_text(bytes) .. (counting and " so far, counting…" or "")),
          info_row("Location", tilde(p.path.value)),
          info_row("Chosen", table.concat(names, "\n")) },
      } },
  }
end

local function details()
  local p = pane()
  local here = p.path.value
  local chosen = chosen_entries(p)
  if #chosen > 1 then return details_of_several(p, chosen) end
  local entry = chosen[1]
  local path = entry and join(here, entry.name) or here
  local s = fs.stat(path)
  if not s then return nil end
  local info = entry and entry.info or fileart.info { name = here:match("([^/]+)$") or "/", dir = true }
  local name = entry and entry.name or (here == "/" and "/" or here:match("([^/]+)$"))
  local preview
  if not s.dir and info.kind == "image" and thumbnails_on then
    local thumb = fs.thumbnail(path, 640, s.mtime)
    if thumb then preview = Image { thumb, fit = "contain", self = "stretch", height = 220, radius = style.round(20) } end
  end
  preview = preview or Box { self = "stretch", height = 170, align = "center",
    fileart.icon { info = info, size = 128, open = false } }
  local size_text
  if s.dir then
    local count = fs.size(path)
    size_text = count and (bytes_text(count.bytes) .. " · " .. count.files .. (count.files == 1 and " file" or " files")
                           .. ", " .. count.folders .. (count.folders == 1 and " folder" or " folders")) or "Counting…"
  else
    size_text = bytes_text(s.size) .. (s.size >= 1024 and string.format(" (%d bytes)", s.size) or "")
  end
  local apps = not s.dir and fs.apps(path) or {}
  local open_with = { gap = 6, self = "stretch", align = "stretch" }
  for i, app in ipairs(apps) do
    if i > 4 then break end
    open_with[#open_with + 1] = ui.row { title = app.name, subtitle = i == 1 and "Default" or nil, id = "app:" .. app.id,
      leading = Icon { "open_in_new", size = 18, color = style.on_variant },
      on_click = function()
        local ok, why = fs.open(path, app.id)
        if not ok then toasts.show(tostring(why), { icon = "error" }) end
      end }
  end
  local location = entry and here or fs.parent(here)
  return Column {
    width = DETAILS_W, self = "stretch", radius = style.round(28), background = style.container_low, clip = true,
    enter = { opacity = 0, translate_x = 40 }, exit = { opacity = 0, translate_x = 40 },
    animate = { opacity = style.fade, translate_x = style.slide },
    Row { height = 56, padding = { 0, 8, 0, 20 }, align = "center",
      Text { "Details", grow = 1, size = 16, weight = 600, font = style.font, color = style.on_surface },
      ui.icon_button { "close", size = 36, id = "details:close", on_click = function() details_open.value = false end } },
    Scroll { grow = 1, height = 0, fade = style.edge_fade,
      Column { padding = { 0, 20, 20, 20 }, gap = 14, align = "stretch",
        preview,
        Column { gap = 2, align = "start",
          Text { name, wrap = true, width = DETAILS_W - 40, size = 18, weight = 600, font = style.font, color = style.on_surface },
          Text { s.link and "Link to " .. (s.target or "?") or info.label, size = 13, font = style.font,
                 color = style.on_variant } },
        Column { gap = 0, align = "stretch",
          info_row("Size", size_text),
          info_row("Location", tilde(location), here ~= "/" and function()
            visit(p, location, not entry and name or nil)
          end or nil),
          info_row("Modified", full_date(s.mtime)),
          info_row("Accessed", full_date(s.atime)),
          info_row("Changed", full_date(s.ctime)),
          info_row("Owner", tostring(s.owner) .. " · " .. tostring(s.group)),
          info_row("Permissions", permissions(s.mode)) },
        #apps > 0 and Text { "Open with", size = 13, weight = 600, font = style.font, color = style.on_variant } or nil,
        #apps > 0 and Column(open_with) or nil,
      } },
  }
end

-- Doing things with what's chosen

local function quote(text) return "'" .. text:gsub("'", "'\\''") .. "'" end

local function copy_text(text, what)
  exec.run("wl-copy -- " .. quote(text))
  toasts.show(what .. " copied", { icon = "content_copy" })
end

local function paths_of(p, entries)
  local out = {}
  for i, e in ipairs(entries) do out[i] = join(p.path.value, e.name) end
  return out
end

-- Opened: one folder in the pane, more in tabs; files in their applications.
local function open_entries(p, entries)
  local folders = 0
  for _, e in ipairs(entries) do if e.dir then folders = folders + 1 end end
  for _, e in ipairs(entries) do
    if e.dir and folders > 1 then open_tab(join(p.path.value, e.name)) else open(p, e) end
  end
end

local function open_with(path, id)
  local ok, why = fs.open(path, id)
  if not ok then toasts.show(tostring(why), { icon = "error" }) end
end

local function run(path)
  local ok, why = fs.run(path)
  if not ok then toasts.show("Couldn't run it: " .. tostring(why), { icon = "error" }) end
end

local function set_bookmark(path, on)
  local ok, why = places.bookmark(path, on)
  if not ok then toasts.show("Couldn't change the bookmarks: " .. tostring(why), { icon = "error" }) return end
  toasts.show(on and "Added to the sidebar" or "Taken out of the sidebar", { icon = on and "bookmark_add" or "bookmark_remove" })
end

-- What the selection bar offers first: what suits them all.
local function suited(entries)
  local kinds = {}
  for _, e in ipairs(entries) do kinds[e.dir and "folder" or e.info.kind] = true end
  local only = next(kinds)
  if next(kinds, only) then only = nil end
  if only == "image" or only == "vector" then return "View", "visibility" end
  if only == "video" or only == "audio" then return "Play", "play_arrow" end
  if only == "folder" then return "Open", "folder_open" end
  return "Open", "open_in_new"
end

-- "Other application…": every application, searched, in a side sheet; with
-- "Always use" it becomes the default for that kind of file.
local other = state(nil)        -- { path, name }
local other_query = state("")
local other_always = state(true)

local function choose_other(path, name)
  other_query.value, other_always.value = "", true
  other.value = { path = path, name = name }
  callia.focus("other:search:input")
end

-- The right-click menu: for what's chosen ("entries"), the folder ("folder")
-- or a place in the sidebar ("place"); a page of it (the applications, the
-- sorting) takes its place, with a way back.
local menu = state(nil)

open_menu = function(p, what, page, item)
  menu.value = { pane = p, what = what, page = page or "main", item = item }
end

local function to_page(m, page)
  return function() menu.value = { pane = m.pane, what = m.what, item = m.item, page = page } end
end

local function menu_items(m)
  local p = m.pane
  local here = p.path.value
  local items = {}
  local function add(item) items[#items + 1] = item end
  local entries = m.what == "entries" and chosen_entries(p) or {}
  local one = #entries == 1 and entries[1]
  local one_path = one and join(here, one.name)
  if m.page == "apps" then
    local path = one_path or here
    add { "Open with", icon = "arrow_back", on_click = to_page(m, "main") }
    add "-"
    for i, app in ipairs(fs.apps(path)) do
      if i > 8 then break end
      add { app.name, icon = i == 1 and "star" or "apps", trailing = i == 1 and "Default" or nil,
            on_click = function() open_with(path, app.id) end }
    end
    add "-"
    add { "Other application…", icon = "more_horiz", on_click = function() choose_other(path, one and one.name or here) end }
    return items
  end
  if m.page == "sort" then
    add { "Sort by", icon = "arrow_back", on_click = to_page(m, "main") }
    add "-"
    for _, by in ipairs { { "name", "Name", "sort_by_alpha" }, { "size", "Size", "straighten" },
                          { "modified", "Modified", "schedule" } } do
      add { by[2], icon = by[3], selected = sort_by.value == by[1], on_click = function() set_sort(by[1], descending.value) end }
    end
    add "-"
    add { "Reversed", icon = descending.value and "check_box" or "check_box_outline_blank",
          on_click = function() set_sort(sort_by.value, not descending.value) end }
    return items
  end
  if m.what == "place" then
    local path = m.item.path
    add { "Open", icon = "folder_open", on_click = function() visit(p, path) end }
    add { "Open in new tab", icon = "tab", on_click = function() open_tab(path) end }
    add { "Copy path", icon = "content_copy", on_click = function() copy_text(path, "The path") end }
    if m.item.bookmark then
      add "-"
      add { "Remove from sidebar", icon = "bookmark_remove", on_click = function() set_bookmark(path, false) end }
    end
    return items
  end
  if m.what == "entries" and #entries > 0 then
    local label = suited(entries)
    add { #entries > 1 and (label .. " " .. #entries .. " items") or label, icon = "open_in_new",
          trailing = "Enter", on_click = function() open_entries(p, entries) end }
    if one and one.dir then
      add { "Open in new tab", icon = "tab", on_click = function() open_tab(one_path) end }
    elseif one then
      add { "Open with", icon = "apps", trailing = "›", on_click = to_page(m, "apps") }
      if one.exec then add { "Run", icon = "terminal", on_click = function() run(one_path) end } end
    end
    add "-"
    add { #entries > 1 and "Copy paths" or "Copy path", icon = "content_copy",
          on_click = function()
            copy_text(table.concat(paths_of(p, entries), "\n"), #entries > 1 and "The paths" or "The path")
          end }
    if one and one.dir then
      local marked = places.bookmarked(one_path)
      add { marked and "Remove from sidebar" or "Add to sidebar", icon = marked and "bookmark_remove" or "bookmark_add",
            on_click = function() set_bookmark(one_path, not marked) end }
    end
    add { "Select all", icon = "select_all", trailing = "Ctrl+A", on_click = function() choose_all(p) end }
    add "-"
    add { "Properties", icon = "info", trailing = "Alt+Enter", on_click = function() details_open.value = true end }
    return items
  end
  local marked = places.bookmarked(here)
  add { "New folder", icon = "create_new_folder", trailing = "Ctrl+Shift+N", on_click = function() make(p, "folder") end }
  add { "New file", icon = "note_add", on_click = function() make(p, "file") end }
  add "-"
  add { "Show hidden files", icon = hidden.value and "check_box" or "check_box_outline_blank", trailing = "Ctrl+H",
        on_click = function() hidden.value = not hidden.value end }
  add { "Sort by", icon = "sort", trailing = "›", on_click = to_page(m, "sort") }
  local icons = view_of(p) == "icons"
  add { icons and "View as a list" or "View as icons", icon = icons and "view_list" or "grid_view",
        trailing = icons and "Ctrl+1" or "Ctrl+2", on_click = function() set_view(p, icons and "list" or "icons") end }
  add { "Refresh", icon = "refresh", trailing = "F5", on_click = function() shown[p.id] = nil rebuild() end }
  add "-"
  add { marked and "Remove from sidebar" or "Add to sidebar", icon = marked and "bookmark_remove" or "bookmark_add",
        on_click = function() set_bookmark(here, not marked) end }
  add { "Copy path", icon = "content_copy", on_click = function() copy_text(here, "The path") end }
  add { "Select all", icon = "select_all", trailing = "Ctrl+A", on_click = function() choose_all(p) end }
  add { "Properties", icon = "info", trailing = "Alt+Enter", on_click = function() details_open.value = true end }
  return items
end

-- ui.menu's open state, as it reads and closes it: the menu's.
local menu_open = setmetatable({}, {
  __index = function(_, k) if k == "value" then return menu.value ~= nil end end,
  __newindex = function(_, k, v) if k == "value" and not v then menu.value = nil end end,
})

local function context_menu()
  local m = menu.value
  if not m then return nil end
  local spec = { open = menu_open, place = "pointer", width = 260, id = "context" }
  for _, item in ipairs(menu_items(m)) do spec[#spec + 1] = item end
  return ui.menu(spec)()
end

-- The selection bar: over the bottom of the view while anything's chosen,
-- the count, what suits them first, then the usual.
selection_bar = function(p)
  return function()
    local entries = chosen_entries(p)
    if #entries == 0 then return nil end
    local label, icon = suited(entries)
    local one = #entries == 1 and entries[1]
    local ink = style.on_primary_container
    local function action(name, tip, on_click)
      return ui.tooltip { tip, id = "selbar:" .. p.id .. ":" .. name, place = "above",
        Box { width = 40, height = 40, radius = style.round(20), cursor = "pointer", align = "center",
              hovered = { background = callia.alpha(ink, 0.1) }, animate = { background = style.soft },
              on_click = on_click,
          Icon { name, size = 20, color = ink } } }
    end
    return Column { self = "stretch", align = "center", justify = "end", padding = { 0, 16, 16, 16 },
      Row {
        id = "selbar:" .. p.id, height = 54, radius = style.round(27), background = style.primary_container,
        shadow = style.shadow, padding = { 0, 7, 0, 22 }, gap = 4, align = "center",
        enter = { translate_y = 90, opacity = 0 }, exit = { translate_y = 90, opacity = 0 },
        animate = { translate_y = style.slide, opacity = style.fade },
        Text { tostring(#entries), size = 26, weight = 750, font = style.font, color = ink },
        Box { width = 8 },
        Text { #entries == 1 and "item" or "items", size = 13, weight = 500, font = style.font,
               color = callia.alpha(ink, 0.8) },
        Box { width = 10 },
        ui.button { label, icon = icon, kind = "filled", size = "small", id = "selbar:" .. p.id .. ":main",
                    on_click = function() open_entries(p, entries) end },
        Box { width = 4 },
        (one and not one.dir) and action("apps", "Open with", function() open_menu(p, "entries", "apps") end) or nil,
        action("content_copy", #entries > 1 and "Copy paths" or "Copy path", function()
          copy_text(table.concat(paths_of(p, entries), "\n"), #entries > 1 and "The paths" or "The path")
        end),
        action("info", "Properties", function() details_open.value = true end),
        action("more_vert", "More", function() open_menu(p, "entries") end),
        Box { width = 1, height = 24, background = callia.alpha(ink, 0.2) },
        action("close", "Choose nothing", function() choose_one(p, nil) end),
      },
    }
  end
end

local function other_sheet()
  local o = other.value
  if not o then return nil end
  local query = other_query.value:lower()
  local list = {}
  for _, app in ipairs(fs.all_apps()) do
    if query == "" or app.name:lower():find(query, 1, true)
       or app.id:lower():gsub("%.desktop$", ""):find(query, 1, true) then
      list[#list + 1] = app
    end
  end
  local function close() other.value = nil end
  local function pick(app)
    if other_always.value then
      local ok, why = fs.set_default(o.path, app.id)
      if not ok then toasts.show("Couldn't make it the default: " .. tostring(why), { icon = "error" }) end
    end
    close()
    open_with(o.path, app.id)
  end
  return ui.sheet { id = "other", title = "Open with", width = 420, on_close = close,
    Text { "An application for “" .. o.name:match("([^/]*)$") .. "”", wrap = true, size = 14, font = style.font,
           color = style.on_variant },
    ui.search { id = "other:search", value = other_query.value, placeholder = "Search applications",
                on_change = function(v) other_query.value = v end,
                on_submit = function() if list[1] then pick(list[1]) end end },
    #list == 0 and ui.empty { icon = "search_off", title = "No application", text = "None is called that", compact = true }
      or Scroll { grow = 1, height = 0, gap = 2, fade = style.edge_fade, items = list, row_height = 48,
                  key = function(app) return app.id end,
                  row = function(app)
                    return Row { id = "otherapp:" .. app.id, height = 48, padding = { 0, 14 }, gap = 14, align = "center",
                      self = "stretch", radius = style.round(16), cursor = "pointer",
                      hovered = { background = callia.alpha(style.on_surface, 0.08) }, animate = { background = style.soft },
                      on_click = function() pick(app) end,
                      Icon { "apps", size = 20, color = style.primary },
                      Text { app.name, grow = 1, max_lines = 1, size = 14, font = style.font, color = style.on_surface } }
                  end },
    Row { gap = 4, align = "center", self = "stretch",
      ui.checkbox { id = "other:always", checked = other_always.value,
                    on_change = function(v) other_always.value = v end },
      Text { "Always use for this kind of file", size = 14, font = style.font, color = style.on_surface,
             grow = 1, cursor = "pointer", on_click = function() other_always.value = not other_always.value end } },
  }
end

-- The sidebar

local function place_row(item, narrow, here)
  local on = here == item.path
  local hue = style.hue(item.hue or "primary")
  local ink = on and style.on_secondary_container or style.on_surface
  local icon = Icon { item.icon, size = 20, fill = on and 1 or 0, color = on and style.on_secondary_container or hue.accent }
  local go_there = function(button)
    if button == "middle" then open_tab(item.path) return end
    if button == "right" then open_menu(pane(), "place", nil, item) return end
    if button ~= "left" then return end
    visit(pane(), item.path)
  end
  local look = {
    background = on and style.secondary_container or style.clear,
    hovered = { background = on and style.hover(style.secondary_container, style.on_secondary_container)
                              or callia.alpha(style.on_surface, 0.06) },
    animate = { background = style.soft },
  }
  if narrow then
    return Box { id = "place:" .. item.path, width = 56, height = 44, self = "center", radius = style.round(22),
      background = look.background, hovered = look.hovered, animate = look.animate, on_click = go_there,
      ui.tooltip { item.name, place = "right", icon } }
  end
  local label = { grow = 1, gap = 4, align = "stretch",
    Text { item.name, size = 14, max_lines = 1, font = style.font, weight = on and 600 or 450, color = ink } }
  local usage = item.drive and fs.usage(item.path)
  if usage and usage.total > 0 then
    label[#label + 1] = ui.progress { value = 1 - usage.free / usage.total, width = math.max(40, sidebar_w.value - 90),
                                      wavy = false }
    label[#label + 1] = Text { bytes_text(usage.free) .. " free of " .. bytes_text(usage.total), size = 11,
                               font = style.font, color = on and style.on_secondary_container or style.on_variant }
  end
  return Row { id = "place:" .. item.path, min_height = 44, padding = { 8, 12, 8, 14 }, gap = 12, align = "center",
    self = "stretch", radius = style.round(22),
    background = look.background, hovered = look.hovered, animate = look.animate, on_click = go_there,
    icon, Column(label) }
end

local function avatar(user)
  return Box { width = 40, height = 40, shape = "cookie9", background = style.primary_container, align = "center",
    Text { user:sub(1, 1):upper(), size = 16, weight = 700, font = style.font, color = style.on_primary_container } }
end

local function sidebar()
  if not show_sidebar.value then return nil end
  local narrow = sidebar_w.value < 160
  local here = pane().path.value
  local column = { gap = 2, align = "stretch", padding = { 4, 0 } }
  for _, item in ipairs(places.list()) do
    if item.heading then
      column[#column + 1] = narrow and Box { height = 9, self = "stretch", align = "center", padding = { 0, 18 },
                                             Box { height = 1, self = "stretch", background = style.outline } }
        or Row { padding = { 12, 0, 4, 14 }, self = "stretch",
                 Text { item.heading, size = 12, weight = 600, font = style.font, color = style.on_variant } }
    else
      column[#column + 1] = place_row(item, narrow, here)
    end
  end
  local user = os.getenv("USER") or "you"
  return Column {
    width = narrow and RAIL or sidebar_w.value, self = "stretch", radius = style.round(28),
    background = style.container_low, padding = { 12, 8 }, gap = 6, align = "stretch",
    narrow and Box { height = 48, self = "stretch", align = "center", avatar(user) }
    or Row { height = 56, gap = 12, padding = { 0, 8 }, align = "center",
      avatar(user),
      Column { grow = 1, gap = 0,
        Text { user, size = 15, weight = 650, max_lines = 1, font = style.font, color = style.on_surface },
        Text { host, size = 11, max_lines = 1, font = style.font, color = style.on_variant } } },
    Scroll { grow = 1, height = 0, fade = style.edge_fade, Column(column) },
  }
end

-- The edge between the sidebar and the rest: dragged, it resizes the
-- sidebar; narrow enough, it's a rail of icons.
local function sidebar_edge()
  if not show_sidebar.value then return nil end
  return Box { width = 12, self = "stretch", cursor = "col-resize",
    on_drag = function(_, _, phase, surface_x)
      local w = math.floor(surface_x - 12 + 0.5)
      if w < 120 then w = RAIL end
      sidebar_w.value = math.max(RAIL, math.min(420, w))
      if phase == "end" then store.set("sidebar", sidebar_w.value) end
    end,
  }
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

-- The folders in the folder being typed that start with what follows the
-- last /, up to ten; hidden ones once a . is typed.
local function suggestions(text)
  local folder, start = text:match("^(.*)/([^/]*)$")
  if not folder then return {} end
  folder = fs.normal(folder == "" and "/" or folder)
  if not folder then return {} end
  local listing = fs.list(folder)
  if not listing or listing.error then return {} end
  local out, lower = {}, start:lower()
  for _, e in ipairs(listing.entries) do
    if e.dir and (start:sub(1, 1) == "." or not e.hidden) and e.name:lower():sub(1, #lower) == lower
       and e.name ~= start then
      out[#out + 1] = join(folder, e.name)
      if #out == 10 then break end
    end
  end
  return out
end

local function path_field(p)
  local text = p.editing.value
  local list = suggestions(text)
  local function done() p.editing.value = nil end
  local function go_to(to)
    local normal = fs.normal(to)
    local s = normal and fs.stat(normal)
    if s and s.dir then visit(p, normal) done()
    elseif s then visit(p, fs.parent(normal), normal:match("([^/]+)$")) done()
    else toasts.show("No folder “" .. to .. "”", { icon = "error" }) end
  end
  -- hover: it takes the pointer but leaves the keyboard with the field.
  local popup = { place = "below", along = "start", offset = 6, hover = true, on_close = function() end,
                  padding = 6, gap = 2, radius = style.round(16), background = style.container, shadow = style.shadow,
                  enter = { opacity = 0, translate_y = -6 }, exit = { opacity = 0 },
                  animate = { opacity = style.fade, translate_y = style.quick } }
  for i, s in ipairs(list) do
    popup[#popup + 1] = Row { id = "suggest:" .. i, height = 36, width = 420, padding = { 0, 12 }, gap = 10,
      align = "center", radius = style.round(12), cursor = "pointer",
      hovered = { background = callia.alpha(style.on_surface, 0.08) },
      on_click = function() p.editing.value = s .. "/" callia.focus("pathfield") end,
      Icon { "folder", size = 18, fill = 1, color = style.primary },
      Text { tilde(s), size = 13, max_lines = 1, font = style.font, color = style.on_surface } }
  end
  return Row {
    height = 44, radius = style.round(22), background = style.container, padding = { 0, 6, 0, 16 }, grow = 1, width = 0,
    gap = 10,
    align = "center",
    Icon { "edit_location_alt", size = 20, color = style.primary },
    Input { id = "pathfield", grow = 1, value = text, focus = true, font = style.font, size = 14,
            color = style.on_surface, cursor_color = style.primary, selection_color = callia.alpha(style.primary, 0.3),
            on_change = function(v) p.editing.value = v end,
            on_submit = function(v) go_to(v) end,
            on_key = function(key)
              if key == "Escape" then done() return true end
              if key == "Tab" and list[1] then p.editing.value = list[1] .. "/" return true end
            end },
    ui.icon_button { "close", size = 36, id = "pathfield:close", on_click = done },
    #list > 0 and Popup(popup) or nil,
  }
end

local function crumbs(p)
  if p.editing.value then return path_field(p) end
  local here = p.path.value
  local parts, at = {}, ""
  local rest = here
  if here == home or here:sub(1, #home + 1) == home .. "/" then
    parts[1] = { "Home", home, "home" }
    rest, at = here:sub(#home + 1), home
  else
    parts[1] = { "/", "/", "hard_drive" }
  end
  for part in rest:gmatch("[^/]+") do
    at = at .. "/" .. part
    parts[#parts + 1] = { part, at }
  end
  -- As many of the last ones as fit (about 7.5 px a letter, 46 around),
  -- the first always; the rest behind an ellipsis.
  local room = (screen.width or 1200) - 24 - 20 - 150 - 46 - 44 - 108 - 88 - 12
  if show_sidebar.value then room = room - (sidebar_w.value < 160 and RAIL or sidebar_w.value) - 12 end
  if pane().search.value then room = room - 220 end
  local function width(c) return math.min(220, #c[1] * 7.5) + 20 + (c[3] and 24 or 0) + 22 end
  room = room - width(parts[1]) - 22
  local first = #parts
  while first > 2 and room - width(parts[first - 1]) > 0 and first > #parts - 4 do
    room = room - width(parts[first - 1])
    first = first - 1
  end
  if #parts == 1 then first = 2 end
  local items = { gap = 2, align = "center" }
  for i, c in ipairs(parts) do
    if i == 1 or i >= first then
      local last = i == #parts
      if i > 1 then
        items[#items + 1] = Icon { i == first and first > 2 and "more_horiz" or "chevron_right", size = 18,
                                   color = style.on_variant }
      end
      items[#items + 1] = Row {
        id = "crumb:" .. c[2], height = 32, radius = style.round(16), padding = { 0, 10 }, gap = 6, align = "center",
        cursor = "pointer",
        hovered = { background = callia.alpha(style.on_surface, 0.08) }, animate = { background = style.soft },
        on_click = function(button)
          if button == "middle" then open_tab(c[2]) elseif not last then visit(p, c[2]) end
        end,
        c[3] and Icon { c[3], size = 18, color = style.primary, fill = 1 } or nil,
        Text { c[1], size = 14, font = style.font, max_lines = 1, max_width = 220,
               weight = last and 650 or 450, color = last and style.on_surface or style.on_variant },
      }
    end
  end
  return Row {
    height = 44, radius = style.round(22), background = style.container, padding = { 0, 6 }, grow = 1, width = 0,
    align = "center", clip = true, cursor = "text",
    -- The empty part types a path.
    on_click = function() p.editing.value = here == "/" and "/" or here .. "/" end,
    Row(items), Spacer { grow = 1 },
  }
end

local function search_box(p)
  local value = p.search.value
  if not value then
    return ui.tooltip { "Search in this folder (Ctrl+F)", id = "tip:search",
      ui.icon_button { "search", id = "search:open", on_click = function()
        p.search.value = "" callia.focus("search:input")
      end } }
  end
  return ui.search { id = "search", value = value, placeholder = "Search in this folder", width = 260, height = 44,
                     background = style.container,
                     on_change = function(v) p.search.value = v end }
end

local function toolbar()
  local p = pane()
  local t = tab()
  return Row {
    height = 64, radius = style.round(26), background = style.container_low, padding = { 0, 10 }, gap = 8,
    align = "center", self = "stretch",
    Row { gap = 3, align = "center",
      ui.tooltip { "Back (Alt+Left)", id = "tip:back", nav("arrow_back", #p.back > 0, function() go_back(p) end, "back") },
      ui.tooltip { "Forward (Alt+Right)", id = "tip:forward",
                   nav("arrow_forward", #p.forward > 0, function() go_forward(p) end, "forward") },
      ui.tooltip { "Up (Backspace)", id = "tip:up", nav("arrow_upward", p.path.value ~= "/", function() go_up(p) end, "up") } },
    crumbs(p),
    search_box(p),
    ui.segmented { id = "view", small = true, value = view_of(p),
                   options = { { "list", nil, "view_list" }, { "icons", nil, "grid_view" } },
                   on_change = function(v) set_view(p, v) end },
    ui.tooltip { "Split (F3)", id = "tip:split",
      ui.icon_button { "vertical_split", id = "split", selected = #t.panes == 2, on_click = toggle_split } },
    ui.tooltip { "Details (Alt+Enter)", id = "tip:details",
      ui.icon_button { "info", id = "details", selected = details_open.value,
                       on_click = function() details_open.value = not details_open.value end } },
  }
end

-- The tabs: the active one joins the toolbar below it.

local function tab_names(t)
  local names = {}
  for _, p in ipairs(t.panes) do
    local here = p.path.value
    names[#names + 1] = here == home and "Home" or here == "/" and "/" or here:match("([^/]+)$")
  end
  return names
end

local function tab_bar()
  local list = tabs.value
  local row = { height = 52, gap = 4, align = "end", padding = { 0, 0, 0, 38 }, self = "stretch" }
  for i, t in ipairs(list) do
    local on = i == tab_at.value
    local content = { gap = 6, align = "center" }
    content[#content + 1] = Icon { "folder", size = 16, fill = on and 1 or 0, color = on and style.primary or style.on_variant }
    for k, n in ipairs(tab_names(t)) do
      if k > 1 then
        content[#content + 1] = Box { width = 2, height = 16, radius = 1, background = callia.alpha(style.on_surface, 0.25) }
      end
      content[#content + 1] = Text { n, size = 14, max_lines = 1, max_width = 160, font = style.font,
                                     weight = on and 600 or 450, color = on and style.on_surface or style.on_variant }
    end
    local body = Row {
      id = "tab:" .. i, height = on and 46 or 40, padding = { 0, #list > 1 and 6 or 16, 0, 14 }, gap = 6,
      align = "center", radius = on and { style.round(16), style.round(16), 0, 0 } or style.round(20),
      background = on and style.container_low or style.container,
      hovered = not on and { background = style.hover(style.container, style.on_surface) } or nil,
      animate = { background = style.soft, height = style.quick },
      on_click = function(button)
        if button == "middle" then close_tab(i) else tab_at.value = i end
      end,
      Row(content),
      #list > 1 and ui.icon_button { "close", size = 26, id = "tabclose:" .. i, on_click = function() close_tab(i) end } or nil,
    }
    if on then
      row[#row + 1] = Row { align = "end", gap = 0,
        style.fillet("bottom", "end", 12, style.container_low), body, style.fillet("bottom", "start", 12, style.container_low) }
    else
      row[#row + 1] = Box { padding = { 0, 0, 6, 0 }, body }
    end
  end
  row[#row + 1] = Box { padding = { 0, 0, 8, 4 },
    ui.tooltip { "New tab (Ctrl+T)", id = "tip:newtab", place = "right",
      ui.icon_button { "add", size = 32, id = "newtab", on_click = function() open_tab() end } } }
  return Row(row)
end

-- Keys

local function move(by, extend)
  local p = pane()
  local list = rows(p)
  if not list or #list == 0 then return end
  local step = by
  if by == "up" or by == "down" then
    local across = 1
    if view_of(p) == "icons" then local _, columns = grid_items(p, list) across = columns end
    step = by == "up" and -across or across
  end
  local i = index_of(list, p.selected.value)
  if step == "home" then i = 1
  elseif step == "end" then i = #list
  elseif not i then i = step > 0 and 1 or #list
  else i = math.max(1, math.min(#list, i + step)) end
  -- With Shift, from the anchor to there.
  if extend then choose_range(p, list[i].name) else choose_one(p, list[i].name) end
end

local function open_selected()
  local p = pane()
  local entries = chosen_entries(p)
  if #entries > 0 then open_entries(p, entries) return end
  local list = rows(p)
  local i = list and index_of(list, p.selected.value)
  if i then open(p, list[i]) end
end

-- Typing letters jumps to the first name starting with them; what's typed
-- starts over after a second without a key. The same letter again goes on
-- to the next name starting with it.
local typed, typed_serial = "", 0
local function type_to_select(text)
  local p = pane()
  local list = rows(p)
  if not list or #list == 0 then return end
  typed_serial = typed_serial + 1
  local mine = typed_serial
  callia.after(1, function() if typed_serial == mine then typed = "" end end)
  typed = typed .. text:lower()
  local from = 1
  if #typed > 1 and typed == string.rep(typed:sub(1, 1), #typed) then
    -- One letter pressed again: the next name with it.
    typed = typed:sub(1, 1)
    from = (index_of(list, p.selected.value) or 0) + 1
  end
  for k = 0, #list - 1 do
    local e = list[(from - 1 + k) % #list + 1]
    if e.lower:sub(1, #typed) == typed then choose_one(p, e.name) return end
  end
end

local function refresh()
  -- The watch keeps folders current; this builds the views again.
  shown[pane().id] = nil
  rebuild()
end

local shortcuts = ui.keys {
  ["ctrl+q"] = callia.quit,
  ["ctrl+w"] = function() close_tab(tab_at.value) end,
  ["ctrl+t"] = function() open_tab() end,
  ["ctrl+Tab"] = function() cycle_tab(1) end, ["ctrl+shift+Tab"] = function() cycle_tab(-1) end,
  ["ctrl+shift+ISO_Left_Tab"] = function() cycle_tab(-1) end,
  ["ctrl+Page_Down"] = function() cycle_tab(1) end, ["ctrl+Page_Up"] = function() cycle_tab(-1) end,
  ["ctrl+h"] = function() hidden.value = not hidden.value end,
  ["ctrl+l"] = function() local p = pane() p.editing.value = p.path.value == "/" and "/" or p.path.value .. "/" end,
  ["ctrl+f"] = function() local p = pane() p.search.value = p.search.value or "" callia.focus("search:input") end,
  ["ctrl+1"] = function() set_view(pane(), "list") end, ["ctrl+2"] = function() set_view(pane(), "icons") end,
  ["ctrl+plus"] = function() zoom(pane(), 1) end, ["ctrl+equal"] = function() zoom(pane(), 1) end,
  ["ctrl+KP_Add"] = function() zoom(pane(), 1) end,
  ["ctrl+minus"] = function() zoom(pane(), -1) end, ["ctrl+KP_Subtract"] = function() zoom(pane(), -1) end,
  ["ctrl+0"] = function() zoom(pane(), 0) end,
  ["ctrl+shift+n"] = function() make(pane(), "folder") end,
  F3 = toggle_split,
  F5 = refresh, ["ctrl+r"] = refresh,
  F9 = function() show_sidebar.value = not show_sidebar.value store.set("show_sidebar", show_sidebar.value) end,
  ["alt+Return"] = function() details_open.value = not details_open.value end,
  BackSpace = function() go_up(pane()) end, ["alt+Up"] = function() go_up(pane()) end,
  ["alt+Left"] = function() go_back(pane()) end, ["alt+Right"] = function() go_forward(pane()) end,
  ["alt+Home"] = function() visit(pane(), home) end,
  Up = function() move("up") end, Down = function() move("down") end,
  Left = function() if view_of(pane()) == "icons" then move(-1) else return false end end,
  Right = function() if view_of(pane()) == "icons" then move(1) else return false end end,
  Page_Up = function() move(-10) end, Page_Down = function() move(10) end,
  Home = function() move("home") end, End = function() move("end") end,
  Return = open_selected,
  ["ctrl+a"] = function() choose_all(pane()) end,
  ["shift+Up"] = function() move("up", true) end, ["shift+Down"] = function() move("down", true) end,
  ["shift+Left"] = function() if view_of(pane()) == "icons" then move(-1, true) else return false end end,
  ["shift+Right"] = function() if view_of(pane()) == "icons" then move(1, true) else return false end end,
  ["shift+Page_Up"] = function() move(-10, true) end, ["shift+Page_Down"] = function() move(10, true) end,
  ["shift+Home"] = function() move("home", true) end, ["shift+End"] = function() move("end", true) end,
  Menu = function() local p = pane() open_menu(p, next(p.chosen.value) and "entries" or "folder") end,
  ["shift+F10"] = function() local p = pane() open_menu(p, next(p.chosen.value) and "entries" or "folder") end,
  Escape = function()
    local p = pane()
    if other.value then other.value = nil
    elseif new_open.value then new_open.value = nil
    elseif p.editing.value then p.editing.value = nil
    elseif p.search.value then p.search.value = nil
    elseif p.kind.value then p.kind.value = nil
    elseif next(p.chosen.value) then choose_one(p, nil)
    else return false end
  end,
}

local function on_key(key, mods, text)
  -- Alt+1 … 8, that tab; Alt+9, the last.
  local n = mods.alt and not mods.ctrl and not mods.shift and tonumber(key)
  if n and n >= 1 then
    tab_at.value = n == 9 and #tabs.value or math.min(n, #tabs.value)
    return true
  end
  if shortcuts(key, mods, text) then return true end
  -- What's left that types something: type to select (not with the sheet open).
  if text and text ~= "" and text:match("^%S$") and not mods.ctrl and not mods.alt and not mods.super
     and not other.value then
    type_to_select(text)
    return true
  end
  return false
end

local function panes()
  local t = tab()
  local list = {}
  for i, p in ipairs(t.panes) do list[#list + 1] = pane_view(t, i, p) end
  return list
end

return Window {
  title = function()
    local here = pane().path.value
    return (here == "/" and "/" or here:match("([^/]+)$")) .. " — Files"
  end,
  app_id = "callia.files",
  size = { 1200, 760 },
  min_size = { 640, 420 },
  on_key = on_key,
  on_mods = function(mods) mods_held = mods end,

  Box { self = "stretch",
    Row {
      self = "stretch", background = style.window, align = "stretch", gap = 0, padding = 12,
      sidebar,
      sidebar_edge,
      Column { grow = 1, width = 0, self = "stretch", align = "stretch", gap = 0,
        tab_bar,
        toolbar,
        Row { grow = 1, self = "stretch", align = "stretch", gap = 12, padding = { 12, 0, 0, 0 },
          panes,
          function() return details_open.value and details() or nil end,
        },
      },
    },
    other_sheet,
    context_menu,
    toasts.view(),
  },
}
