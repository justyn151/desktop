-- The bar's layout and look, from callia.conf's [bar]: read by bar.lua,
-- corners.lua and Settings, written by Settings and the bar's edit mode.
--
--   barlayout.look(get)        { style, edge, thickness, gap, radius, fillet, corners, background, spacing, icon_size }
--   barlayout.sections(get)    { start = {capsule...}, centre = ..., ["end"] = ... }, a capsule a list of module names
--   barlayout.parse(line)      "a (b c) d" -> { {"a"}, {"b","c"}, {"d"} }
--   barlayout.format(capsules) the other way
--   barlayout.modules          the modules, in Settings' order, each { name, label, icon }
--
-- get(section, key, default) reads a value, as conf.get does (the default).
-- The style was [bar] layout before 1.7.2, under other names: layout = island
-- is style = floating, layout = capsules is style = island.

local conf = require "conf"

local barlayout = {}

barlayout.styles = { "floating", "island", "latch" }
barlayout.edges = { "top", "bottom", "left", "right" }
barlayout.section_names = { "start", "centre", "end" }

barlayout.modules = {
  { "workspaces", "Workspaces", "workspaces" },
  { "clock", "Clock", "schedule" },
  { "media", "What's playing", "music_note" },
  { "bell", "Notifications", "notifications" },
  { "bluetooth", "Bluetooth", "bluetooth" },
  { "network", "Network", "wifi" },
  { "volume", "Volume", "volume_up" },
  { "battery", "Battery", "battery_full" },
  { "title", "Window title", "title" },
  { "keyboard", "Keyboard layout", "keyboard" },
  { "resources", "Processor and memory", "memory" },
  { "netspeed", "Network speed", "swap_vert" },
  { "weather", "Weather", "partly_cloudy_day" },
  { "power", "Power", "power_settings_new" },
}
local known = {}
for _, m in ipairs(barlayout.modules) do known[m[1]] = m end
function barlayout.module(name) return known[name] end

local function one_of(value, list, default)
  for _, v in ipairs(list) do if v == value then return value end end
  return default
end

function barlayout.look(get)
  get = get or conf.get
  local name = get("bar", "style", "")
  if name == "" then
    name = get("bar", "layout", "island") == "capsules" and "island" or "floating"
  end
  local thickness = get("bar", "thickness", get("bar", "height", 34))
  return {
    style = one_of(name, barlayout.styles, "floating"),
    edge = one_of(get("bar", "edge", "top"), barlayout.edges, "top"),
    thickness = math.max(24, math.min(64, thickness)),
    gap = math.max(0, math.min(32, get("bar", "gap", 6))),           -- From the edge (floating, island).
    radius = math.max(0, get("bar", "radius", thickness / 2)),       -- Its corners (floating, island).
    fillet = math.max(4, math.min(48, get("bar", "fillet", 14))),    -- Latch's inward corners.
    corners = get("bar", "corners", false),                          -- Latched: the screen's other corners round too.
    background = one_of(get("bar", "background", style and style.glass and "glass" or "solid"),
                        { "solid", "glass", "none" }, "solid"),
    spacing = math.max(0, math.min(32, get("bar", "spacing", 8))),   -- Between capsules.
    icon_size = math.max(12, math.min(28, get("bar", "icon_size", 16))),
    -- Its colours: surface (the default), or one of the scheme's containers.
    theme = one_of(get("bar", "theme", "surface"), barlayout.themes, "surface"),
  }
end

barlayout.themes = { "surface", "primary", "secondary", "tertiary" }

-- The bar's fill and what's drawn on it, for a theme: { fill, ink, muted, accent, on_accent }.
function barlayout.colors(theme)
  if theme == "primary" or theme == "secondary" or theme == "tertiary" then
    local ink = style["on_" .. theme .. "_container"]
    return { fill = style[theme .. "_container"], ink = ink, muted = callia.alpha(ink, 0.72),
             accent = style[theme], on_accent = style["on_" .. theme] }
  end
  return { fill = style.surface, ink = style.on_surface, muted = style.on_variant,
           accent = style.primary, on_accent = style.on_primary }
end

function barlayout.parse(line)
  local capsules, open = {}, nil
  line = (line or ""):gsub("%(", " ( "):gsub("%)", " ) ")
  for word in line:gmatch("%S+") do
    if word == "(" then
      open = open or {}
    elseif word == ")" then
      if open and #open > 0 then capsules[#capsules + 1] = open end
      open = nil
    elseif open then
      open[#open + 1] = word
    else
      capsules[#capsules + 1] = { word }
    end
  end
  if open and #open > 0 then capsules[#capsules + 1] = open end
  return capsules
end

function barlayout.format(capsules)
  local words = {}
  for _, c in ipairs(capsules) do
    words[#words + 1] = #c == 1 and c[1] or "(" .. table.concat(c, " ") .. ")"
  end
  return table.concat(words, " ")
end

-- What the bar showed before 1.7.2, from its on and off keys: the same, as
-- sections.
local function old_default(get)
  local status = {}
  if get("bar", "notifications", true) then status[#status + 1] = "bell" end
  if get("bar", "bluetooth", true) then status[#status + 1] = "bluetooth" end
  if get("bar", "network", true) then status[#status + 1] = "network" end
  status[#status + 1] = "volume"
  status[#status + 1] = "battery"
  return {
    start = get("bar", "workspaces", true) and { { "workspaces" } } or {},
    centre = { { "clock" } },
    ["end"] = { { "media" }, status },
  }
end

function barlayout.sections(get)
  get = get or conf.get
  local lines, any = {}, false
  for _, name in ipairs(barlayout.section_names) do
    lines[name] = get("bar", name, nil) -- An empty line is a section left empty.
    any = any or lines[name] ~= nil
  end
  if not any then return old_default(get) end
  local sections = {}
  for _, name in ipairs(barlayout.section_names) do sections[name] = barlayout.parse(lines[name]) end
  return sections
end

-- Sections as callia.conf's lines, in order, for conf.set's table form.
function barlayout.lines(sections)
  local t = {}
  for _, name in ipairs(barlayout.section_names) do t[#t + 1] = { name, barlayout.format(sections[name] or {}) } end
  return t
end

-- A copy to change.
function barlayout.copy(sections)
  local t = {}
  for _, name in ipairs(barlayout.section_names) do
    t[name] = {}
    for i, c in ipairs(sections[name] or {}) do t[name][i] = { table.unpack(c) } end
  end
  return t
end

-- Where a module is: its section, its capsule's place, its place in it.
function barlayout.find(sections, module)
  for _, name in ipairs(barlayout.section_names) do
    for i, c in ipairs(sections[name]) do
      for j, m in ipairs(c) do
        if m == module then return name, i, j end
      end
    end
  end
end

-- The changes the list in Settings and the bar's edit mode make, each on a
-- copy, returned. A capsule moves as a whole; a module leaves its capsule.
local order = barlayout.section_names
local function section_index(name) for i, n in ipairs(order) do if n == name then return i end end end

-- The capsule at section, i one place along (by -1 or 1), into the next
-- section past either end.
function barlayout.move(sections, section, i, by)
  local s = barlayout.copy(sections)
  local list = s[section]
  local c = table.remove(list, i)
  if not c then return s end
  local j = i + by
  if j >= 1 and j <= #list + 1 then
    table.insert(list, j, c)
  else
    local k = section_index(section) + by
    if k < 1 or k > #order then table.insert(list, i, c) return s end
    local other = s[order[k]]
    table.insert(other, by > 0 and 1 or #other + 1, c)
  end
  return s
end

-- The capsule at section, i joined with the next one (by 1) or the one
-- before (-1).
function barlayout.join(sections, section, i, by)
  local s = barlayout.copy(sections)
  local list = s[section]
  local a, b = math.min(i, i + by), math.max(i, i + by)
  if a < 1 or b > #list then return s end
  for _, m in ipairs(list[b]) do table.insert(list[a], m) end
  table.remove(list, b)
  return s
end

-- The capsule at section, i split, each module a capsule of its own.
function barlayout.split(sections, section, i)
  local s = barlayout.copy(sections)
  local list = s[section]
  local c = table.remove(list, i)
  if not c then return s end
  for j = #c, 1, -1 do table.insert(list, i, { c[j] }) end
  return s
end

-- A module taken out of the bar.
function barlayout.remove(sections, module)
  local s = barlayout.copy(sections)
  local name, i, j = barlayout.find(s, module)
  if not name then return s end
  table.remove(s[name][i], j)
  if #s[name][i] == 0 then table.remove(s[name], i) end
  return s
end

-- A module put in a section at place i (the end when nil), as a capsule of
-- its own, or into the capsule at i with into; taken from where it was.
function barlayout.place(sections, module, section, i, into)
  local s = barlayout.remove(sections, module)
  local list = s[section]
  if into and list[i] then
    table.insert(list[i], module)
  else
    table.insert(list, math.min(i or #list + 1, #list + 1), { module })
  end
  return s
end

-- The modules not in the bar.
function barlayout.missing(sections)
  local list = {}
  for _, m in ipairs(barlayout.modules) do
    if not barlayout.find(sections, m[1]) then list[#list + 1] = m end
  end
  return list
end

-- Where a panel opening from the bar goes, as bindings for its Column on a
-- fill layer: at the top on the right, under the bar; over it on the
-- bottom; beside it on a side. Tiling keeps the bar at the top.
-- A bar panel's place: on the bar's edge, in its corner; or, once
-- place.follow(origin, width, id) says what opened it (ui.origin's, read
-- when it opens) and the card's width (a number or a function) and id,
-- under the opener: centred on it along the bar, kept on the screen, beside
-- it on a side bar. The panel's Column takes align, justify and padding;
-- ui.motion("panel") takes corner, so the card grows out of the opener.
function barlayout.panel(get)
  local look = barlayout.look(get)
  local function at() return compositor.mode() == "floating" and look.edge or "top" end
  local place = {}
  local function read(v) if type(v) == "function" then return v() end return v end

  -- Where the card's corner goes in the area the bars leave: { left|right, top|bottom }.
  function place.corner()
    local a = at()
    local o = place.origin and place.origin()
    local corner = { top = a ~= "bottom" and 6 or nil, bottom = a == "bottom" and 6 or nil }
    if a == "left" then corner.left = 6 else corner.right = 6 end
    if not o or not o.right then return corner end
    local area_w, area_h = o.x + o.width + o.right, o.y + o.height + o.bottom
    if a == "top" or a == "bottom" then
      local w = read(place.width) or 0
      corner.right = nil
      corner.left = math.floor(math.max(6, math.min(o.x + o.width / 2 - w / 2, area_w - w - 6)))
    else
      local b = place.id and callia.bounds(place.id)
      local h = b and b.height or 420 -- Before it was ever shown: about a panel's.
      corner.top = math.floor(math.max(6, math.min(o.y + o.height / 2 - h / 2, area_h - h - 6)))
    end
    return corner
  end

  function place.follow(origin, width, id)
    place.origin, place.width, place.id = origin, width, id
  end

  place.justify = function() return at() == "bottom" and "end" or "start" end
  place.align = function()
    local c = place.corner()
    return c.left and "start" or "end"
  end
  place.padding = function()
    local c = place.corner()
    return { c.top or 0, c.right or 0, c.bottom or 0, c.left or 0 }
  end
  return place
end

return barlayout
