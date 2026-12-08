-- Presets (1.7): the desktop's whole look under a name, local presets =
-- require "presets". A look is the widgets (desktop.conf), the wallpaper and
-- how it fits, how the next one comes in, and callia.conf's [style] keys the
-- editor sets. The editor's undo keeps its steps as looks too.
--
-- presets.conf, beside callia.conf, a section a preset, in the order saved:
--
--   [Evening]
--   wallpaper = /home/me/Pictures/walls/evening.jpg
--   fit = fill
--   transition = ink
--   style.mode = dark
--   desktop = [eDP-1: clock]\nkind = clock\n...   (desktop.conf, newlines as \n)
--
-- Each component reads the file as a state, so a preset saved in the editor
-- shows in the desktop's menu at once.

local conf = require "conf"
local layout = require "layout"

local presets = {}
presets.path = callia.directory .. "/presets.conf"
presets.file = files.read(presets.path)
presets.STYLE_KEYS = { "mode", "glass", "tint", "blur", "opacity", "roundness" }

-- The look now.
function presets.snapshot()
  local parsed = {}
  local f = io.open(conf.path)
  if f then parsed = conf.parse(f:read("a")) f:close() end
  local s = { desktop = layout.file.value, wallpaper = wallpaper.path, mode = wallpaper.mode,
              transition = parsed.wallpaper and parsed.wallpaper.transition or nil, style = {} }
  for _, key in ipairs(presets.STYLE_KEYS) do s.style[key] = parsed.style and parsed.style[key] or nil end
  return s
end

-- Back to a look: only what differs is written.
function presets.restore(s)
  if s.desktop ~= layout.file.value then
    if s.desktop then layout.write(s.desktop) else os.remove(layout.path) end
  end
  if s.wallpaper and (s.wallpaper ~= wallpaper.path or s.mode ~= wallpaper.mode) then
    local f = io.open(s.wallpaper)
    if f then
      f:close()
      wallpaper.set(s.wallpaper, s.mode)
    end
  end
  local now = presets.snapshot()
  if s.transition ~= now.transition then conf.set(conf.path, "wallpaper", "transition", s.transition) end
  for _, key in ipairs(presets.STYLE_KEYS) do
    if now.style[key] ~= s.style[key] then conf.set(conf.path, "style", key, s.style[key]) end
  end
end

local function escape(text) return (text:gsub("\\", "\\\\"):gsub("\n", "\\n")) end
local function unescape(text)
  return (text:gsub("\\(.)", function(c) return c == "n" and "\n" or c end))
end

-- Every preset, in order: { name, look }.
function presets.list()
  local list, current = {}, nil
  for line in ((presets.file.value or "") .. "\n"):gmatch("([^\n]*)\n") do
    local name = line:match("^%s*%[(.-)%]%s*$")
    if name then
      current = { name = name, look = { style = {} } }
      list[#list + 1] = current
    elseif current and not line:match("^%s*[#;]") then
      local key, value = line:match("^%s*([%w_.]+)%s*=%s*(.-)%s*$")
      local look = current.look
      if key == "wallpaper" then look.wallpaper = value
      elseif key == "fit" then look.mode = value
      elseif key == "transition" then look.transition = value
      elseif key == "desktop" then look.desktop = unescape(value)
      elseif key and key:match("^style%.") then look.style[key:sub(7)] = value end
    end
  end
  return list
end

local function write(list)
  local out = { "# callia's presets, a section each: the widgets, the wallpaper and the style.",
                "# The editor's Style panel saves them; the desktop's menu applies them.", "" }
  for _, p in ipairs(list) do
    local look = p.look
    out[#out + 1] = "[" .. p.name .. "]"
    if look.wallpaper then out[#out + 1] = "wallpaper = " .. look.wallpaper end
    if look.mode then out[#out + 1] = "fit = " .. look.mode end
    if look.transition then out[#out + 1] = "transition = " .. look.transition end
    for _, key in ipairs(presets.STYLE_KEYS) do
      if look.style[key] then out[#out + 1] = "style." .. key .. " = " .. look.style[key] end
    end
    if look.desktop then out[#out + 1] = "desktop = " .. escape(look.desktop) end
    out[#out + 1] = ""
  end
  local temp = presets.path .. ".new"
  local f = io.open(temp, "w")
  if not f then return end
  f:write(table.concat(out, "\n"))
  f:close()
  os.rename(temp, presets.path)
end

-- The look now under name (a name with brackets or newlines is cleaned);
-- one of that name already is replaced in its place.
function presets.save(name)
  name = (name or ""):gsub("[%[%]\n]", ""):match("^%s*(.-)%s*$")
  local list = presets.list()
  if name == "" then name = "Preset " .. (#list + 1) end
  local entry = { name = name, look = presets.snapshot() }
  for i, p in ipairs(list) do
    if p.name == name then
      list[i] = entry
      write(list)
      return name
    end
  end
  list[#list + 1] = entry
  write(list)
  return name
end

function presets.remove(name)
  local list = presets.list()
  for i = #list, 1, -1 do
    if list[i].name == name then table.remove(list, i) end
  end
  write(list)
end

function presets.apply(name)
  for _, p in ipairs(presets.list()) do
    if p.name == name then presets.restore(p.look) return true end
  end
  return false
end

-- Whether the look now is this one (its widgets, wallpaper and style).
function presets.matches(look)
  local now = presets.snapshot()
  if (now.desktop or "") ~= (look.desktop or "") or now.wallpaper ~= look.wallpaper then return false end
  for _, key in ipairs(presets.STYLE_KEYS) do
    if now.style[key] ~= look.style[key] then return false end
  end
  return true
end

return presets
