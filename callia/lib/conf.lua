-- Settings files in the ini format desk reads (callia.conf, dwl.conf,
-- wall.conf, shot.conf): local conf = require "conf".
--
--   conf.get(section, key, default)   a value from callia.conf, as default's type
--   conf.parse(text)                  { section = { key = "value" } }
--   conf.value(parsed, section, key, default)
--   conf.set(path, section, key, value)  one value changed, the rest kept
--
-- callia.conf's [animation], [font] and [style] are callia's; any other
-- section is a component's own, such as [bar]. Saving callia.conf with one of
-- those changed runs the components again, so conf.get outside a binding
-- sees the new value.

local conf = {}

conf.path = callia.directory and callia.directory .. "/callia.conf"

local function trim(text) return (text:gsub("^%s+", ""):gsub("%s+$", "")) end

function conf.parse(text)
  local sections, current = {}, ""
  for line in (text or ""):gmatch("[^\n]+") do
    line = trim(line)
    local name = line:match("^%[(.*)%]$")
    if name then
      current = trim(name)
      sections[current] = sections[current] or {}
    elseif line ~= "" and not line:match("^[#;]") then
      local key, value = line:match("^([^=]-)%s*=%s*(.*)$")
      if key then
        value = value:match('^"(.*)"$') or value
        sections[current] = sections[current] or {}
        sections[current][key] = value
      end
    end
  end
  return sections
end

local function read_text(path)
  local file = path and io.open(path, "r")
  if not file then return nil end
  local text = file:read("*a")
  file:close()
  return text
end

-- The value as default's type: a boolean takes true/false (yes/no, on/off),
-- a number a number; anything that isn't one gives default.
function conf.value(parsed, section, key, default)
  local value = parsed[section] and parsed[section][key]
  if value == nil then return default end
  if type(default) == "boolean" then
    local word = value:lower()
    if word == "true" or word == "yes" or word == "on" or word == "1" then return true end
    if word == "false" or word == "no" or word == "off" or word == "0" then return false end
    return default
  elseif type(default) == "number" then
    return tonumber(value) or default
  end
  return value
end

function conf.get(section, key, default)
  return conf.value(conf.parse(read_text(conf.path)), section, key, default)
end

-- The key's line replaced, or the key added at the end of its section (the
-- section made when missing). The file is written whole and renamed into
-- place, so what watches it never reads half of it.
-- value nil takes the key out. key a table sets several at once, in one
-- write: { start = "clock", centre = "" }, or { { "start", "clock" }, ... }
-- in that order (false takes one out).
local function edit(lines, section, key, value)
  local entry = value ~= nil and key .. " = " .. tostring(value) or nil
  local current, last = "", nil
  for i, line in ipairs(lines) do
    local name = line:match("^%s*%[(.*)%]%s*$")
    if name then
      current = trim(name)
      if current == section then last = i end
    elseif current == section then
      if trim(line:match("^([^=]*)=") or "") == key and not line:match("^%s*[#;]") then
        if entry then lines[i] = entry else table.remove(lines, i) end
        return
      end
      if line:match("%S") then last = i end
    end
  end
  if not entry then return end
  if last then
    table.insert(lines, last + 1, entry)
  elseif section == "" then
    table.insert(lines, 1, entry) -- Outside any section: before the first.
  else
    if #lines > 0 and lines[#lines]:match("%S") then lines[#lines + 1] = "" end
    lines[#lines + 1] = "[" .. section .. "]"
    lines[#lines + 1] = entry
  end
end

function conf.set(path, section, key, value)
  local lines = {}
  for line in ((read_text(path) or ""):gsub("\n$", "") .. "\n"):gmatch("([^\n]*)\n") do
    lines[#lines + 1] = line
  end
  if #lines == 1 and lines[1] == "" then lines = {} end
  if type(key) == "table" then
    -- In order when given as { { key, value }, ... }; sorted otherwise, so
    -- the same change makes the same file.
    local pairs_list = key
    if not key[1] then
      pairs_list = {}
      for k, v in pairs(key) do pairs_list[#pairs_list + 1] = { k, v } end
      table.sort(pairs_list, function(a, b) return a[1] < b[1] end)
    end
    for _, kv in ipairs(pairs_list) do
      local v = kv[2]
      if v == false then v = nil end
      edit(lines, section, kv[1], v)
    end
  else
    edit(lines, section, key, value)
  end
  local directory = path:match("^(.*)/[^/]*$")
  if directory then os.execute("mkdir -p '" .. directory:gsub("'", "'\\''") .. "'") end
  local temp = path .. ".new"
  local file = io.open(temp, "w")
  if not file then return false end
  file:write(table.concat(lines, "\n"), "\n")
  file:close()
  return os.rename(temp, path)
end

return conf
