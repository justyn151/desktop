-- Whether the computer runs on its battery: local power = require "power".
--
--   power.on_battery()   false when plugged in, or without a battery; a
--                        binding reading it follows, within ten seconds

local power = {}

local function read(path)
  local file = io.open(path, "r")
  local text = file and file:read("l")
  if file then file:close() end
  return text
end

-- The kernel doesn't tell when these change, so they're read again.
local root = "/sys/class/power_supply/"
local names = {}
local list = io.popen("ls " .. root .. " 2>/dev/null")
for name in list and list:lines() or function() end do
  local kind = read(root .. name .. "/type")
  -- Not a mouse's or a phone's: theirs are the device's own.
  if kind == "Battery" and read(root .. name .. "/scope") ~= "Device" then names[#names + 1] = root .. name .. "/status" end
end
if list then list:close() end

local function now()
  for _, path in ipairs(names) do
    if read(path) == "Discharging" then return true end
  end
  return false
end
local on = state(now())
if #names > 0 then callia.every(10, function() on.value = now() end) end

function power.on_battery() return on.value end

return power
