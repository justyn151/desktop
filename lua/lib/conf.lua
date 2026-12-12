-- Settings files in the ini format desk reads (picker.conf, dwl.conf,
-- wall.conf, shot.conf): local conf = require "conf".
--
--   conf.get(section, key, default)   a value from picker.conf, as default's type
--   conf.parse(text)                  { section = { key = "value" } }
--   conf.value(parsed, section, key, default)
--   conf.set(path, section, key, value)  one value changed, the rest kept
--   conf.entries(text, section)       { { key, value }, ... } in order, for [keys]
--   conf.blocks(text, section)        a section that repeats ([rule], [monitor]):
--                                     { { key = "value" }, ... }, one per block
--   conf.set_blocks(path, section, list)  every such block written again from
--                                     list, in its order, where the first was
--
-- picker.conf's [animation], [font] and [style] are callia's; any other
-- section is a component's own, such as [bar]. Saving picker.conf with one of
-- those changed runs the components again, so conf.get outside a binding
-- sees the new value.

local conf = {}

conf.path = callia.directory and callia.directory .. "/picker.conf"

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

-- A section's keys in the order they're written, each { key, value };
-- the last block of that name when it repeats.
function conf.entries(text, section)
  local list, current = {}, nil
  for line in (text or ""):gmatch("[^\n]+") do
    line = trim(line)
    local name = line:match("^%[(.*)%]$")
    if name then
      current = trim(name)
      if current == section then list = {} end
    elseif current == section and line ~= "" and not line:match("^[#;]") then
      local key, value = line:match("^([^=]-)%s*=%s*(.*)$")
      if key then list[#list + 1] = { key, value:match('^"(.*)"$') or value } end
    end
  end
  return list
end

-- Each block of a section that repeats, as { key = "value" }, in order.
function conf.blocks(text, section)
  local list, block = {}, nil
  for line in (text or ""):gmatch("[^\n]+") do
    line = trim(line)
    local name = line:match("^%[(.*)%]$")
    if name then
      block = nil
      if trim(name) == section then block = {} list[#list + 1] = block end
    elseif block and line ~= "" and not line:match("^[#;]") then
      local key, value = line:match("^([^=]-)%s*=%s*(.*)$")
      if key then block[key] = value:match('^"(.*)"$') or value end
    end
  end
  return list
end

-- The blocks' keys in a steady order: the ones named in order first, then
-- the rest sorted.
local function block_lines(section, block, order)
  local lines, done = { "[" .. section .. "]" }, {}
  for _, key in ipairs(order or {}) do
    if block[key] ~= nil and block[key] ~= false then
      lines[#lines + 1] = key .. " = " .. tostring(block[key])
      done[key] = true
    end
  end
  local rest = {}
  for key, value in pairs(block) do
    if not done[key] and value ~= false and type(key) == "string" then rest[#rest + 1] = key end
  end
  table.sort(rest)
  for _, key in ipairs(rest) do lines[#lines + 1] = key .. " = " .. tostring(block[key]) end
  return lines
end

-- Every [section] block taken out (its header, keys and the blank lines in
-- it; comments are kept where they were) and list's written in their place:
-- where the first was, else before options.before's first section (and the
-- comments just above it), else at the end. options.order: keys first.
function conf.set_blocks(path, section, list, options)
  options = options or {}
  local lines = {}
  for line in ((read_text(path) or ""):gsub("\n$", "") .. "\n"):gmatch("([^\n]*)\n") do
    lines[#lines + 1] = line
  end
  if #lines == 1 and lines[1] == "" then lines = {} end
  local kept, at, inside = {}, nil, false
  for _, line in ipairs(lines) do
    local name = line:match("^%s*%[(.*)%]%s*$")
    if name then inside = trim(name) == section end
    if inside then
      if name and not at then at = #kept + 1 end
      if line:match("^%s*[#;]") then kept[#kept + 1] = line end
    else
      kept[#kept + 1] = line
    end
  end
  if not at and options.before then
    for i, line in ipairs(kept) do
      local name = line:match("^%s*%[(.*)%]%s*$")
      if name and trim(name) == options.before then
        at = i
        while at > 1 and kept[at - 1]:match("^%s*[#;]") do at = at - 1 end
        break
      end
    end
  end
  local block_text = {}
  for _, block in ipairs(list) do
    for _, l in ipairs(block_lines(section, block, options.order)) do block_text[#block_text + 1] = l end
    block_text[#block_text + 1] = ""
  end
  if at then
    -- One blank line before what follows, none doubled.
    while kept[at] and not kept[at]:match("%S") do table.remove(kept, at) end
    if #block_text == 0 then
      -- Nothing there now: what was above stays apart from what follows.
      if at > 1 and kept[at] and kept[at - 1]:match("%S") then table.insert(kept, at, "") end
    else
      for i = #block_text, 1, -1 do table.insert(kept, at, block_text[i]) end
    end
  else
    if #block_text > 0 then
      if #kept > 0 and kept[#kept]:match("%S") then kept[#kept + 1] = "" end
      for _, l in ipairs(block_text) do kept[#kept + 1] = l end
    end
  end
  while #kept > 0 and not kept[#kept]:match("%S") do kept[#kept] = nil end
  local directory = path:match("^(.*)/[^/]*$")
  if directory then os.execute("mkdir -p '" .. directory:gsub("'", "'\\''") .. "'") end
  local temp = path .. ".new"
  local file = io.open(temp, "w")
  if not file then return false end
  file:write(table.concat(kept, "\n"), "\n")
  file:close()
  return os.rename(temp, path)
end

-- The file written back as it was, for an undo: text nil removes it.
function conf.restore(path, text)
  if text == nil then return os.remove(path) end
  local temp = path .. ".new"
  local file = io.open(temp, "w")
  if not file then return false end
  file:write(text)
  file:close()
  return os.rename(temp, path)
end

function conf.read(path) return read_text(path) end

return conf
