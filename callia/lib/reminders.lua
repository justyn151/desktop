-- reminders: the alarm picker cal's sheets and todo's pane share. An item's
-- alarms are minutes before its start (a task's due); the shell's calendar
-- service sends them as cards. An all-day item's start is its midnight, so
-- its choices are times of the day itself or the day before.
--
--   local reminders = require "reminders"
--   reminders.editor { id = "x", alarms = item.alarms, all_day = false,
--                      default = collection.alarm, on_change = function(list) ... end }
--   reminders.label(15)       "15 min before"
--   reminders.parse("2 h")    120 (minutes), or nil

local ui = require "ui"

local M = {}

local timed = { { 0, "At the time" }, { 5, "5 min" }, { 15, "15 min" },
                { 30, "30 min" }, { 60, "1 hour" }, { 1440, "1 day" } }
local whole_day = { { -540, "On the day, 9:00", "That day" }, { 900, "Day before, 9:00", "Day before" },
                    { 2340, "2 days before, 9:00", "2 days before" }, { 9180, "A week before, 9:00", "A week before" } }

local function amount(m)
  if m % 1440 == 0 then return (m // 1440) .. (m == 1440 and " day" or " days") end
  if m % 60 == 0 then return (m // 60) .. (m == 60 and " hour" or " hours") end
  return m .. " min"
end

-- One alarm in words.
function M.label(m, all_day)
  if all_day then
    for _, c in ipairs(whole_day) do if c[1] == m then return c[2] end end
    -- Before midnight: that many days before, at the time of day it leaves.
    local days = m > 0 and (m + 1439) // 1440 or 0
    local at = days * 1440 - m
    return (days == 0 and "On the day" or days == 1 and "Day before" or days .. " days before")
           .. string.format(", %d:%02d", at // 60, at % 60)
  end
  if m == 0 then return "At the time" end
  if m < 0 then return amount(-m) .. " after" end
  return amount(m) .. " before"
end

-- Typed words: "10", "45 min", "2 h", "3 days", "1 week" (before).
function M.parse(text)
  local words = tostring(text or ""):lower():gsub("%s*before%s*$", "")
  local n, unit = words:match("^%s*(%d+)%s*(%a*)%s*$")
  n = tonumber(n)
  if not n then return nil end
  local scale = (unit == "" or unit:match("^m")) and 1 or unit:match("^h") and 60 or unit:match("^d") and 1440
                or unit:match("^w") and 10080 or nil
  if not scale or n * scale > 99999 then return nil end
  return n * scale
end

local function has(list, m)
  for _, v in ipairs(list or {}) do if v == m then return true end end
  return false
end

-- t: id, alarms (a list, or nil), all_day, default (the collection's minutes,
-- for an item with none of its own), on_change(list).
function M.editor(t)
  local list = t.alarms or {}
  local choices = t.all_day and whole_day or timed
  local function toggle(m)
    local out = {}
    for _, v in ipairs(list) do if v ~= m then out[#out + 1] = v end end
    if not has(list, m) then out[#out + 1] = m end
    table.sort(out, function(a, b) return a > b end)
    t.on_change(out)
  end
  local said
  if #list > 0 then
    local words = {}
    for _, m in ipairs(list) do words[#words + 1] = M.label(m, t.all_day) end
    said = table.concat(words, ", ")
  elseif t.default and not t.all_day then
    said = M.label(t.default) .. " (the calendar's)"
  else
    said = "No reminder"
  end
  local rows = { Row { gap = 16, align = "center", padding = { 0, 8, 0, 4 }, height = 36,
    Icon { #list > 0 and "notifications_active" or "notifications", size = 20, color = style.on_variant },
    ui.text(said, { size = 14, grow = 1, max_lines = 2 }) } }
  local per = t.all_day and 2 or 3
  for r = 0, (#choices - 1) // per do
    local row = Row { gap = 6, padding = { 0, 0, 0, 40 } }
    for k = r * per + 1, math.min(#choices, r * per + per) do
      local c = choices[k]
      row[#row + 1] = ui.chip { c[3] or c[2], id = t.id .. ":alarm:" .. c[1], kind = "filter",
                                selected = has(list, c[1]), on_click = function() toggle(c[1]) end }
    end
    rows[#rows + 1] = row
  end
  -- Ones typed in, or not among the choices: removable.
  local others = Row { gap = 6, padding = { 0, 0, 0, 40 } }
  for _, m in ipairs(list) do
    local listed = false
    for _, c in ipairs(choices) do listed = listed or c[1] == m end
    if not listed then
      others[#others + 1] = ui.chip { M.label(m, t.all_day), id = t.id .. ":alarm:" .. m, kind = "input",
                                      on_remove = function() toggle(m) end }
    end
  end
  if #others > 0 then rows[#rows + 1] = others end
  if not t.all_day then
    rows[#rows + 1] = Column { padding = { 2, 0, 0, 40 }, align = "stretch",
      Row { height = 36, padding = { 0, 12, 0, 12 }, radius = style.round(10), align = "center",
            background = style.container_high, cursor = "text",
        Input { id = t.id .. ":alarm:typed", grow = 1, value = "", placeholder = "Other: 2 hours, 3 days…",
                font = style.font, size = 13, color = style.on_surface, placeholder_color = style.on_variant,
                cursor_color = style.primary,
                on_submit = function(text)
                  local m = M.parse(text)
                  if m and not has(list, m) then toggle(m) end
                end } } }
  end
  return Column { gap = 6, align = "stretch", rows }
end

return M
