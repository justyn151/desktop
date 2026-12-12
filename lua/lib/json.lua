-- JSON read into Lua: local json = require "json".
--
--   json.decode(text)   the value, or nil and what's wrong. null is nil: gone
--                       from an object, and a hole in an array.

local json = {}

local escapes = { b = "\b", f = "\f", n = "\n", r = "\r", t = "\t", ['"'] = '"', ["\\"] = "\\", ["/"] = "/" }
local find, sub, byte = string.find, string.sub, string.byte

local function bad(at, what) error({ json = what .. " at " .. at }, 0) end

local function code(text, at)
  local hex = text:match("^%x%x%x%x", at)
  return hex and tonumber(hex, 16) or bad(at, "a bad \\u")
end

-- From after its opening quote: the string, and where it goes on.
local function string_at(text, at)
  local parts
  while true do
    local stop = find(text, '["\\]', at)
    if not stop then bad(at, "a string without an end") end
    if byte(text, stop) == 34 then
      local rest = sub(text, at, stop - 1)
      if not parts then return rest, stop + 1 end
      parts[#parts + 1] = rest
      return table.concat(parts), stop + 1
    end
    parts = parts or {}
    parts[#parts + 1] = sub(text, at, stop - 1)
    local letter = sub(text, stop + 1, stop + 1)
    at = stop + 2
    if letter == "u" then
      local c = code(text, at)
      at = at + 4
      if c >= 0xD800 and c < 0xDC00 and sub(text, at, at + 1) == "\\u" then
        local low = code(text, at + 2)
        if low >= 0xDC00 and low < 0xE000 then
          c, at = 0x10000 + (c - 0xD800) * 1024 + low - 0xDC00, at + 6
        end
      end
      parts[#parts + 1] = utf8.char(c >= 0xD800 and c < 0xE000 and 0xFFFD or c)
    else
      parts[#parts + 1] = escapes[letter] or bad(stop, "a bad escape")
    end
  end
end

local words = { ["true"] = true, ["false"] = false }

local function value_at(text, at, depth)
  if depth > 200 then bad(at, "too deep") end
  at = find(text, "%S", at) or bad(at, "nothing")
  local c = sub(text, at, at)
  if c == '"' then return string_at(text, at + 1) end
  if c == "{" or c == "[" then
    local object, out, n = c == "{", {}, 0
    local close = object and "}" or "]"
    at = find(text, "%S", at + 1) or bad(at, "no end")
    if sub(text, at, at) == close then return out, at + 1 end
    while true do
      local key
      if object then
        at = find(text, "%S", at) or bad(at, "no end")
        if sub(text, at, at) ~= '"' then bad(at, "expected a key") end
        key, at = string_at(text, at + 1)
        at = select(2, find(text, "^%s*:", at)) or bad(at, "expected a colon")
        at = at + 1
      else
        n = n + 1
        key = n
      end
      out[key], at = value_at(text, at, depth + 1)
      at = find(text, "%S", at) or bad(at, "no end")
      local next_one = sub(text, at, at)
      at = at + 1
      if next_one == close then return out, at end
      if next_one ~= "," then bad(at - 1, "expected a comma") end
    end
  end
  local _, stop, word = find(text, "^(%a+)", at)
  if word == "null" then return nil, stop + 1 end
  if words[word] ~= nil then return words[word], stop + 1 end
  _, stop, word = find(text, "^(%-?[%d.]+[eE]?[+-]?%d*)", at)
  return tonumber(word) or bad(at, "not a value"), stop + 1
end

function json.decode(text)
  local ok, value, at = pcall(value_at, text, 1, 1)
  if not ok then return nil, type(value) == "table" and value.json or tostring(value) end
  if find(text, "%S", at) then return nil, "more after the end" end
  return value
end

return json
