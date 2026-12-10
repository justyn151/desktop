-- How times and weeks are shown, one setting for the whole desktop:
-- callia.conf's [clock] hours (24 or 12) and week_start (monday or sunday),
-- which Settings › Date and time sets. Before [clock], the bar had [bar]
-- hours and the calendar [calendar] clock and week_start: they're read
-- while [clock] doesn't say. local timefmt = require "timefmt".
--
--   timefmt.twelve()        whether it's a 12-hour clock
--   timefmt.time(seconds)   the format for clock.format: "%H:%M", or
--                           "%-I:%M %p" ("%-I:%M:%S %p" with seconds)
--   timefmt.at(t, prefix)   a time (os.time's) as text, with os.date's
--                           prefix before it ("%a "): os.date has no %-I
--   timefmt.sunday_first()  whether weeks start on Sunday

local conf = require "conf"

local timefmt = {}

function timefmt.twelve()
  local v = conf.get("clock", "hours", nil)
  if v == nil then v = conf.get("bar", "hours", nil) end
  if v == nil then v = conf.get("calendar", "clock", "24") end
  return tostring(v) == "12"
end

function timefmt.time(seconds)
  if timefmt.twelve() then return seconds and "%-I:%M:%S %p" or "%-I:%M %p" end
  return seconds and "%H:%M:%S" or "%H:%M"
end

function timefmt.at(t, prefix)
  local text = os.date((prefix or "") .. (timefmt.twelve() and "%I:%M %p" or "%H:%M"), t)
  if timefmt.twelve() then text = text:gsub("0(%d:%d%d)", "%1", 1) end
  return text
end

function timefmt.sunday_first()
  local v = conf.get("clock", "week_start", nil)
  if v == nil then v = conf.get("calendar", "week_start", "monday") end
  return v == "sunday"
end

return timefmt
