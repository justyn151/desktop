-- files' settings and what it remembers, in the same files as the C files
-- reads and writes, so switching between them changes nothing:
--
--   ~/.config/files/files.conf     [view] view, hidden, sort,
--                                  directories_first, click; [thumbnails]
--   ~/.local/state/files/state     [layout] sidebar, show_sidebar, sort,
--                                  sort_reverse, list_zoom, icon_size
--   ~/.local/state/files/views     "icons<TAB>/path" or "list<TAB>/path" a
--                                  line, the folders whose view was switched,
--                                  newest last, the last 1000

local conf = require "conf"

local store = {}

local home = os.getenv("HOME") or "/"
local config_home = os.getenv("XDG_CONFIG_HOME")
if not config_home or config_home:sub(1, 1) ~= "/" then config_home = home .. "/.config" end
local state_home = os.getenv("XDG_STATE_HOME")
if not state_home or state_home:sub(1, 1) ~= "/" then state_home = home .. "/.local/state" end

store.config_path = config_home .. "/files/files.conf"
store.state_path = state_home .. "/files/state"
store.views_path = state_home .. "/files/views"

store.list_zooms = { 0.75, 0.875, 1.0, 1.125, 1.25, 1.5 }
store.icon_sizes = { 48, 64, 80, 96, 128, 160, 192 }

local function read(path)
  local file = io.open(path, "r")
  if not file then return nil end
  local text = file:read("a")
  file:close()
  return text
end

local config = conf.parse(read(store.config_path) or "")
local layout = conf.parse(read(store.state_path) or "")

-- The config's value, as default's type.
function store.config(section, key, default)
  return conf.value(config, section, key, default)
end

-- What the window remembered, as default's type.
function store.get(key, default)
  return conf.value(layout, "layout", key, default)
end

function store.set(key, value)
  if type(value) == "boolean" then value = value and "yes" or "no" end
  layout.layout = layout.layout or {}
  layout.layout[key] = tostring(value)
  conf.set(store.state_path, "layout", key, tostring(value))
end

-- yes and no in the state file, as the C files writes them.
function store.flag(key, default)
  local v = store.get(key, nil)
  if v == nil then return default end
  return v == "yes" or v == "true"
end

-- The index of a zoom: the state holds the value itself.
function store.zoom(key, levels, default)
  local wanted = tonumber(store.get(key, "") or "")
  for i, v in ipairs(levels) do
    if wanted and math.abs(v - wanted) < 0.001 then return i end
  end
  return default
end

-- Folders' own views.
local views, order = {}, {}
for line in (read(store.views_path) or ""):gmatch("[^\n]+") do
  local view, path = line:match("^(%a+)\t(/.*)$")
  if view then
    if views[path] then
      for i, p in ipairs(order) do if p == path then table.remove(order, i) break end end
    end
    views[path] = view == "icons" and "icons" or "list"
    order[#order + 1] = path
  end
end

function store.view(path)
  return views[path] or (store.config("view", "view", "list") == "icons" and "icons" or "list")
end

function store.set_view(path, view)
  if views[path] then
    for i, p in ipairs(order) do if p == path then table.remove(order, i) break end end
  end
  views[path] = view
  order[#order + 1] = path
  while #order > 1000 do views[table.remove(order, 1)] = nil end
  local directory = store.views_path:match("^(.*)/[^/]*$")
  os.execute("mkdir -p '" .. directory:gsub("'", "'\\''") .. "'")
  local temp = store.views_path .. ".new"
  local file = io.open(temp, "w")
  if not file then return end
  for _, p in ipairs(order) do file:write(views[p], "\t", p, "\n") end
  file:close()
  os.rename(temp, store.views_path)
end

return store
