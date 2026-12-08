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
  }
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
    lines[name] = get("bar", name, "")
    any = any or lines[name] ~= ""
  end
  if not any then return old_default(get) end
  local sections = {}
  for _, name in ipairs(barlayout.section_names) do sections[name] = barlayout.parse(lines[name]) end
  return sections
end

-- Where a panel opening from the bar goes, as bindings for its Column on a
-- fill layer: at the top on the right, under the bar; over it on the
-- bottom; beside it on a side. Tiling keeps the bar at the top.
function barlayout.panel(get)
  local look = barlayout.look(get)
  local function at() return compositor.mode() == "floating" and look.edge or "top" end
  return {
    justify = function() return at() == "bottom" and "end" or "start" end,
    align = function() return at() == "left" and "start" or "end" end,
    padding = function()
      local a = at()
      return a == "bottom" and { 0, 6, 6, 0 } or a == "left" and { 6, 0, 0, 6 } or { 6, 6, 0, 0 }
    end,
  }
end

return barlayout
