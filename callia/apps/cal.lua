-- cal, the calendar: the month as a grid of days, events on it from the
-- calendar service (calendar.c: the folders under ~/.local/share/calendars,
-- one .ics per item, vdirsyncer's layout), so what a phone syncs in shows
-- at once. Run it with `callia app cal`, or from the launcher;
-- `callia app cal FILE.ics` shows a file's events, read only.
--
--   views              Month, Week and Day (the header's buttons; M, W, D)
--   the month          a day's events as chips, all-day and multi-day ones
--                      as bars across the days, "+3 more" past what fits;
--                      a day's number opens it, a double-click makes an event
--   week and day       the hours as a grid under a row of the all-day ones,
--                      the time now as a line, events that overlap side by
--                      side; drag across the hours to make one, drag one to
--                      move it (to another day in the week too), its foot to
--                      make it longer or shorter, by quarters of an hour
--   the sidebar        today's agenda; the collections, each shown or hidden
--   moving             the arrows in the header, the wheel over the month,
--                      Left and Right (or Page Up and Down), T for today
--   an event           a click opens it in a sheet, to change its title,
--                      place, notes or calendar, or delete it (Delete too);
--                      Ctrl+Z undoes the last change
--   reminders          chosen in the sheet (lib/reminders.lua); the shell
--                      sends them as cards, with Snooze and Open
--
-- callia.conf's [calendar]: week_start (monday or sunday), clock (24 or 12).

local ui = require "ui"
local timefmt = require "timefmt"
local conf = require "conf"
local reminders = require "reminders"
local ticks = clock -- callia's clock, before clock() below names a time.

local sunday_first = timefmt.sunday_first() -- [clock], lib/timefmt.lua.
local twelve = timefmt.twelve()

local arg = callia.args and callia.args[1]
local opening_day = arg and arg:match("^%d%d%d%d%-%d%d%-%d%d$") -- A day: cal opens at it (the clock panel).
local file = not opening_day and arg or nil -- A .ics to show alone.
local file_name = file and file:match("[^/]+$")

local today = os.date("*t")
local first_day = os.date("%Y-%m-%d")
if file then -- A file opens at its first event.
  local all = calendar.file(file, 0, 4102444800)
  if all and all[1] then first_day = os.date("%Y-%m-%d", all[1].start) end
end
local anchor = callia.keep("cal.day", first_day) -- The day shown: its month, its week, or it.
local view = callia.keep("cal.view", "month")      -- month, week or day.
if opening_day then anchor.value, view.value = opening_day, "day" end
local hidden = callia.keep("cal.hidden", "") -- Collections not shown, "|id|id|".
local show_tasks = callia.keep("cal.tasks", "yes") -- Tasks with a due date shown too.
local opened = state(nil) -- The instance in the sheet.
local day_opened = state(nil) -- The day in the sheet: its "+N more".
local draft = state(nil) -- A new event, before it's saved: { start, finish, all_day, summary, ... }.
local moving = state(nil) -- An event dragged: { key, dmin, dday, resize }.
local making = state(nil) -- Hours dragged out on the grid: { day, a, b } in minutes.
local repeat_open = state(false) -- The repeat's choices shown in a sheet.
local toasts = ui.toasts()
local guarded = require "guarded"
guarded.writes(toasts) -- A file changed outside asks before it's written over.
local editable = not file

local function anchor_parts()
  local y, m, d = anchor.value:match("(%d+)-(%d+)-(%d+)")
  return tonumber(y), tonumber(m), tonumber(d)
end
local function month() local y, m = anchor_parts() return y, m end
local function set_anchor(t) anchor.value = os.date("%Y-%m-%d", t) end
local function go(by)
  local y, m, d = anchor_parts()
  if view.value == "month" then set_anchor(os.time { year = y, month = m + by, day = 1, hour = 12 })
  elseif view.value == "week" then set_anchor(os.time { year = y, month = m, day = d + 7 * by, hour = 12 })
  else set_anchor(os.time { year = y, month = m, day = d + by, hour = 12 }) end
end
local function go_today() set_anchor(os.time()) end
-- Week and day open at the morning: the hours scrolled until the one that
-- puts 07:00 near the top is in view (show scrolls just far enough).
local function morning()
  local visible = (screen.height or 760) - 76 - 170
  callia.show("hour:" .. math.min(23, 7 + math.floor(visible / 48)))
end
local function show_view(v)
  view.value = v
  if v ~= "month" then callia.after(0.1, morning) end -- Once the hours are built.
end
if view.value ~= "month" then callia.after(0.05, morning) end

local function is_hidden(id) return id and hidden.value:find("|" .. id .. "|", 1, true) ~= nil end
local function toggle(id)
  if is_hidden(id) then hidden.value = hidden.value:gsub("|" .. id:gsub("%p", "%%%0") .. "|", "")
  else hidden.value = hidden.value .. "|" .. id .. "|" end
end

-- Days: midnight of a day, and the days between, by the calendar (a
-- change of the clocks doesn't move them).
-- os.date with %-d (the day without its zero), which Lua's doesn't take.
local function date(pattern, t)
  return (os.date((pattern:gsub("%%%-d", "\1")), t):gsub("\1", tostring(tonumber(os.date("%d", t)))))
end
local function midnight(y, m, d) return os.time { year = y, month = m, day = d, hour = 0 } end
local function day_key(t) return os.date("%Y-%m-%d", t) end
local function next_day(t) local d = os.date("*t", t) return midnight(d.year, d.month, d.day + 1) end

local function clock(t)
  if twelve then
    local h = tonumber(os.date("%I", t))
    local m = os.date("%M", t)
    return h .. (m ~= "00" and (":" .. m) or "") .. os.date("%p", t):lower()
  end
  return os.date("%H:%M", t)
end

local function instances(from, to)
  if file then
    local list, problem = calendar.file(file, from, to)
    return list or {}, problem
  end
  local list = {}
  for _, i in ipairs(calendar.range(from, to)) do
    if not is_hidden(i.collection) and (i.kind ~= "task" or show_tasks.value == "yes") then list[#list + 1] = i end
  end
  return list
end

-- An instance spans days (a bar) when it's all day or lasts a day or more.
local function spans(i) return i.all_day or (i.finish or i.start) - i.start >= 86400 end
-- Its last day: an all-day one ends at the midnight after it.
local function last_day(i)
  local finish = i.finish or i.start
  if finish > i.start then finish = finish - 1 end
  return finish
end

local function title_of(i) return (i.summary and i.summary ~= "") and i.summary or "(No title)" end

-- Layout: how big things are, from the window.
local SIDEBAR = 248
local HEADER = 76
local NAMES = 28
local LINE = 22 -- A chip and its gap.

local function sizes()
  local width = (screen.width or 1100) - SIDEBAR - 12 - 12
  local height = (screen.height or 760) - HEADER - NAMES - 24
  return math.max(70, math.floor(width / 7)), math.max(64, math.floor(height / 6))
end

-- The colour of a chip's text over its bar.
local function bar_fill(color) return callia.mix(color, style.surface, 0.68) end

local function open(i) day_opened.value = nil draft.value = nil repeat_open.value = false opened.value = i end

-- A second click on the same thing within 0.45 s.
local pending_click
local function double(key)
  if pending_click == key then pending_click = nil return true end
  pending_click = key
  callia.after(0.45, function() if pending_click == key then pending_click = nil end end)
  return false
end

-- Changes, to undo (Ctrl+Z): each an undo function and what it was.
local history = {}
local function remember(what, undo)
  history[#history + 1] = { what = what, undo = undo }
  if #history > 50 then table.remove(history, 1) end
end
local function undo()
  local entry = table.remove(history)
  if not entry then toasts.show("Nothing to undo", { icon = "undo" }) return end
  entry.undo()
  opened.value = nil
  toasts.show("Undone: " .. entry.what, { icon = "undo" })
end

-- Undo puts back the files a change touched, as they were.
local function keep_file(uid)
  local text, path = calendar.raw(uid)
  return function()
    calendar.delete(uid)
    if text then calendar.write_raw(path, text) end
  end
end

-- A repeating event's rule as its parts: the rule less its end, COUNT, UNTIL.
local function rule_parts(rule)
  if not rule or rule == "" then return nil end
  local parts, count, untl = {}, nil, nil
  for part in rule:gmatch("[^;]+") do
    local k, v = part:match("^(%u+)=(.*)$")
    if k == "COUNT" then count = tonumber(v) elseif k == "UNTIL" then untl = v else parts[#parts + 1] = part end
  end
  return table.concat(parts, ";"), count, untl
end
local function rule_join(base, count, untl)
  if not base or base == "" then return false end
  return base .. (count and (";COUNT=" .. count) or "") .. (untl and (";UNTIL=" .. untl) or "")
end
-- UNTIL for "up to t, not it": a date for all-day series, UTC otherwise.
local function until_before(t, all_day)
  if all_day then return os.date("%Y%m%d", t - 86400) end
  return os.date("!%Y%m%dT%H%M%SZ", t - 1)
end

-- A change to a repeating event asks which: this one, this and the ones
-- after it, or all of them.
local asking = state(nil) -- { title, act(scope) }
local function ask(i, title, act)
  if i.recurring and i.instance then asking.value = { title = title, act = act }
  else act("all") end
end

-- The series split at i (the service copies it whole from i on, a new
-- uid), then fields applied to the new series.
local function split(i, fields, what)
  local master = calendar.item(i.uid)
  if not master or not master.rrule or i.instance <= master.start then return false end
  local text, path = calendar.raw(i.uid)
  local uid = calendar.split(i.uid, i.instance)
  local f = { uid = uid }
  for k, v in pairs(fields) do f[k] = v end
  if fields.start then f.start = i.instance + (fields.start - i.start) end
  if fields.finish then
    local length = (master.finish or master.start) - master.start
    f.finish = i.instance + length + (fields.finish - (i.finish or i.start))
  end
  calendar.save(f)
  remember(what, function()
    calendar.delete(uid)
    calendar.delete(i.uid)
    calendar.write_raw(path, text)
  end)
  return true
end

-- fields (times as the occurrence's) applied as scope says.
local function change(i, fields, what, scope)
  if scope == "following" and split(i, fields, what) then return end
  local back = keep_file(i.uid)
  local f = { uid = i.uid }
  for k, v in pairs(fields) do f[k] = v end
  if scope == "one" then
    f.instance = i.instance
  elseif fields.start or fields.finish then -- The series, by as much as this one moved.
    local master = calendar.item(i.uid)
    if master and fields.start then f.start = master.start + (fields.start - i.start) end
    if master and fields.finish then f.finish = (master.finish or master.start) + (fields.finish - (i.finish or i.start)) end
  end
  calendar.save(f)
  remember(what, back)
end

-- A change to the whole series (its calendar, its rule).
local function edit(what, fields)
  local back = keep_file(fields.uid)
  calendar.save(fields)
  remember(what, back)
end

local function delete_event(i)
  ask(i, "Delete", function(scope)
    local text, path = calendar.raw(i.uid)
    local back = function()
      calendar.delete(i.uid)
      if text then calendar.write_raw(path, text) end
    end
    local master = calendar.item(i.uid)
    if scope == "one" then
      calendar.exclude(i.uid, i.instance)
    elseif scope == "following" and master and i.instance > master.start then
      local base, _, _ = rule_parts(master.rrule)
      calendar.save { uid = i.uid, rrule = rule_join(base, nil, until_before(i.instance, master.all_day)) }
    else
      calendar.delete(i.uid)
    end
    opened.value = nil
    remember("Delete", back)
    local entry = history[#history]
    toasts.show("Deleted “" .. title_of(i) .. "”", {
      icon = "delete", action = "Undo",
      on_action = function()
        if history[#history] == entry then table.remove(history) end
        back()
      end })
  end)
end

-- The calendars an event can go in.
local function event_collections()
  local out = {}
  for _, c in ipairs(calendar.collections) do if c.events then out[#out + 1] = c end end
  return out
end

local function new_event(start, finish, all_day)
  if not editable then return end
  opened.value, day_opened.value = nil, nil
  local first = event_collections()[1]
  draft.value = { start = start, finish = finish, all_day = all_day or false, summary = "", location = "", notes = "",
                  collection = first and first.id or "personal" }
  callia.focus("draft:title")
end

-- A collection's own reminder, for items with none (minutes before), or nil.
local function collection_alarm(id)
  for _, c in ipairs(calendar.collections) do if c.id == id then return c.alarm end end
end

local function commit_draft()
  local d = draft.value
  if not d then return end
  draft.value = nil
  local summary = d.summary:gsub("^%s+", ""):gsub("%s+$", "")
  local uid = calendar.save { kind = "event", summary = summary ~= "" and summary or "New event", start = d.start,
                              finish = d.finish, all_day = d.all_day, collection = d.collection, rrule = d.rrule or false,
                              location = d.location ~= "" and d.location or false,
                              notes = d.notes ~= "" and d.notes or false, alarms = d.alarms }
  remember("New event", function() calendar.delete(uid) end)
end

-- The day t's midnight moved by days, by the calendar.
local function plus_days(t, days)
  local d = os.date("*t", t)
  d.day = d.day + days
  d.isdst = nil
  return os.time(d)
end

-- A task's round box: a click ticks it (a repeating one moves on), Ctrl+Z
-- or the card puts it back.
local function tick_task(i)
  local back = keep_file(i.uid)
  calendar.done(i.uid, not i.done)
  remember(i.done and "Not done" or "Done", back)
end
local function tick_box(i, id, size)
  return Box { id = "tick:" .. id, width = size + 4, height = size + 4, justify = "center", align = "center",
               radius = (size + 4) / 2, cursor = editable and "pointer" or "default",
               hovered = editable and { background = callia.alpha(i.color, 0.2) } or nil,
               on_click = editable and function() tick_task(i) end or nil,
               Icon { i.done and "check_circle" or "radio_button_unchecked", size = size, fill = i.done and 1 or 0,
                      color = i.color } }
end

local function chip_timed(i, id, width)
  return Box { width = width, padding = { 0, 3, 0, 3 }, Row {
    id = id, width = width - 6, height = LINE - 2, align = "center", gap = 5, padding = { 0, 6, 0, 6 }, radius = style.round(6),
    cursor = "pointer", clip = true,
    hovered = { background = callia.alpha(style.on_surface, 0.08) },
    on_click = function() open(i) end,
    i.kind == "task" and tick_box(i, id, 12) or Box { width = 7, height = 7, radius = 4, background = i.color },
    ui.text(clock(i.start), { size = 11, color = style.on_variant }),
    ui.text(title_of(i), { size = 12, max_lines = 1, grow = 1, weight = "medium",
                          color = i.done and style.on_variant or style.on_surface }),
  } }
end

-- A bar's piece in one day: round where it starts and ends, titled where
-- it starts or where the week does.
local function chip_bar(i, id, first, last, width)
  local r = 6
  if i.kind == "task" then -- A task due that day: its box, and lighter.
    return Box {
      id = id, width = width, height = LINE - 2, cursor = "pointer", padding = { 0, 3, 0, 3 },
      on_click = function() open(i) end,
      Row { self = "stretch", grow = 1, align = "center", gap = 4, padding = { 0, 6, 0, 2 }, radius = r, clip = true,
            background = callia.alpha(i.color, 0.14), hovered = { background = callia.alpha(i.color, 0.24) },
        tick_box(i, id, 13),
        ui.text(title_of(i), { size = 12, max_lines = 1, grow = 1, weight = "medium",
                               color = i.done and style.on_variant or style.on_surface }) } }
  end
  return Box {
    id = id, width = width, height = LINE - 2, cursor = "pointer",
    padding = { 0, last and 3 or 0, 0, first and 3 or 0 },
    on_click = function() open(i) end,
    Row {
      self = "stretch", grow = 1, align = "center", padding = { 0, 6, 0, first and 8 or 6 },
      background = bar_fill(i.color), clip = true,
      radius = { first and r or 0, last and r or 0, last and r or 0, first and r or 0 },
      hovered = { background = callia.mix(i.color, style.surface, 0.55) },
      ui.text(title_of(i), { size = 12, max_lines = 1, grow = 1, weight = "medium", color = style.on_surface }),
    },
  }
end

local function spacer(id) return Box { id = id, height = LINE - 2 } end

-- Days in a row (a week, or one): their bars in slots that line up across its days.
local function week_layout(days, list)
  local n = #days
  local week_from, week_to = days[1], next_day(days[n])
  local bars, timed = {}, {}
  for d = 1, n do timed[d] = {} end
  for _, i in ipairs(list) do
    if spans(i) then
      if i.start < week_to and last_day(i) >= week_from then bars[#bars + 1] = i end
    elseif i.start >= week_from and i.start < week_to then
      for d = 1, n do
        if i.start >= days[d] and i.start < next_day(days[d]) then table.insert(timed[d], i) break end
      end
    end
  end
  table.sort(bars, function(a, b)
    if a.start ~= b.start then return a.start < b.start end
    return (a.finish or 0) > (b.finish or 0)
  end)
  local slots = {} -- slots[d][s] = { item, first, last, titled }
  for d = 1, n do slots[d] = {} end
  for _, i in ipairs(bars) do
    local c0, c1 = 1, n
    for d = 1, n do
      if i.start < next_day(days[d]) then c0 = d break end
    end
    local finish = last_day(i)
    for d = n, 1, -1 do
      if finish >= days[d] then c1 = d break end
    end
    local s = 1
    while true do
      local free = true
      for d = c0, c1 do if slots[d][s] then free = false break end end
      if free then break end
      s = s + 1
    end
    for d = c0, c1 do
      slots[d][s] = { item = i, first = i.start >= days[c0], last = finish < next_day(days[c1]),
                      titled = d == c0, span = c1 - c0 + 1 }
    end
  end
  return slots, timed
end

local function day_cell(t, d_slots, d_timed, width, height, in_month)
  local key = day_key(t)
  local number = tonumber(os.date("%d", t))
  local now = os.date("*t")
  local is_today = key == string.format("%04d-%02d-%02d", now.year, now.month, now.day)
  local capacity = math.max(1, math.floor((height - 32) / LINE))
  local depth = 0
  for s in pairs(d_slots) do depth = math.max(depth, s) end
  local total_bars = 0
  for _ in pairs(d_slots) do total_bars = total_bars + 1 end
  local needed = depth + #d_timed
  local lines = needed > capacity and capacity - 1 or needed
  local rows = {}
  for s = 1, math.min(depth, lines) do
    local b = d_slots[s]
    -- A bar is drawn whole from its first day in the week, over the
    -- days after it, which keep its slot empty.
    rows[#rows + 1] = (b and b.titled) and chip_bar(b.item, "bar:" .. key .. ":" .. s .. ":" .. (b.item.uid or ""),
                                                   b.first, b.last, width * b.span)
      or spacer("gap:" .. key .. ":" .. s)
  end
  local shown_count = 0
  for s = 1, math.min(depth, lines) do if d_slots[s] then shown_count = shown_count + 1 end end
  for k = 1, lines - math.min(depth, lines) do
    local i = d_timed[k]
    rows[#rows + 1] = chip_timed(i, "ev:" .. key .. ":" .. k .. ":" .. (i.uid or ""), width)
    shown_count = shown_count + 1
  end
  local more = total_bars + #d_timed - shown_count
  if more > 0 then
    rows[#rows + 1] = Row {
      id = "more:" .. key, height = LINE - 2, padding = { 0, 6, 0, 9 }, radius = style.round(6), align = "center", cursor = "pointer",
      hovered = { background = callia.alpha(style.on_surface, 0.08) },
      on_click = function() opened.value = nil day_opened.value = t end,
      ui.text("+" .. more .. " more", { size = 12, weight = "semibold", color = style.on_variant }),
    }
  end
  return Column {
    id = "day:" .. key, width = width, height = height, gap = 2, align = "start",
    padding = { 4, 0, 4, 0 },
    background = in_month and style.clear or callia.alpha(style.on_surface, 0.025),
    on_click = editable and function()
      if double("day:" .. key) then
        new_event(os.time { year = tonumber(os.date("%Y", t)), month = tonumber(os.date("%m", t)), day = number, hour = 9 },
                  os.time { year = tonumber(os.date("%Y", t)), month = tonumber(os.date("%m", t)), day = number, hour = 10 })
      end
    end or nil,
    Row { height = 26, width = width, padding = { 0, 6, 0, 6 },
      Box {
        id = "open:" .. key, width = 26, height = 26, radius = style.round(13), justify = "center", align = "center", cursor = "pointer",
        background = is_today and style.primary or style.clear,
        hovered = not is_today and { background = callia.alpha(style.on_surface, 0.08) } or nil,
        on_click = function() set_anchor(t) show_view("day") end,
        ui.text(number == 1 and date("%b %-d", t) or tostring(number), {
          size = 12, weight = is_today and "bold" or "medium",
          color = is_today and style.on_primary or in_month and style.on_surface or style.on_variant }),
      },
    },
    rows,
  }
end

local function grid()
  local y, m = month()
  local first = midnight(y, m, 1)
  local weekday = tonumber(os.date("%u", first)) -- 1 Monday ... 7 Sunday.
  local lead = sunday_first and (weekday % 7) or (weekday - 1)
  local start_day = midnight(y, m, 1 - lead)
  local days = {}
  for k = 0, 41 do days[#days + 1] = midnight(y, m, 1 - lead + k) end
  local list, problem = instances(start_day, next_day(days[42]))
  local width, height = sizes()

  local names = {}
  for k = 0, 6 do
    local t = days[k + 1]
    names[#names + 1] = Box { width = width, height = NAMES, padding = { 0, 0, 0, 10 }, justify = "center",
      ui.text(os.date("%a", t):upper(), { size = 11, weight = "semibold", color = style.on_variant }) }
  end
  local weeks = {}
  for w = 0, 5 do
    local wd = {}
    for k = 1, 7 do wd[k] = days[w * 7 + k] end
    local slots, timed = week_layout(wd, list)
    local cells = {}
    for k = 1, 7 do
      cells[#cells + 1] = day_cell(wd[k], slots[k], timed[k], width, height, tonumber(os.date("%m", wd[k])) == m)
    end
    weeks[#weeks + 1] = Row { gap = 0, cells }
    weeks[#weeks + 1] = Box { height = 1, width = width * 7, background = callia.alpha(style.outline, 0.35) }
  end
  table.remove(weeks)
  return Column {
    id = "month", grow = 1, align = "start", gap = 0, clip = true,
    background = style.container_lowest, radius = style.round(24), padding = { 6, 0, 6, 0 },
    on_scroll = function(down) if down ~= 0 then go(down > 0 and 1 or -1) end end,
    problem and ui.text(problem, { size = 12, color = style.danger }) or false,
    Row { gap = 0, names },
    weeks,
  }
end

-- Week and day: the hours as a grid.
local HOUR = 48 -- An hour's height.
local GUTTER = 56 -- The hours' labels.
local SNAP = 15 -- Minutes.

local function snap(minutes) return math.floor(minutes / SNAP + 0.5) * SNAP end

local function view_days()
  local y, m, d = anchor_parts()
  if view.value == "day" then return { midnight(y, m, d) } end
  local weekday = tonumber(os.date("%u", midnight(y, m, d)))
  local lead = sunday_first and (weekday % 7) or (weekday - 1)
  local days = {}
  for k = 0, 6 do days[#days + 1] = midnight(y, m, d - lead + k) end
  return days
end

-- A day's timed events, side by side where they overlap: each { item, a,
-- b (its part of the day), col, of }.
local function placed(list, day0, day1)
  local evs = {}
  for _, i in ipairs(list) do
    if not spans(i) then
      local a, b = math.max(i.start, day0), math.min(math.max(i.finish or i.start, i.start + 900), day1)
      if a < day1 and b > day0 then evs[#evs + 1] = { item = i, a = a, b = math.max(b, a + 900) } end
    end
  end
  table.sort(evs, function(x, y) if x.a ~= y.a then return x.a < y.a end return x.b > y.b end)
  local cluster, cluster_end, columns = {}, nil, {}
  local function close()
    for _, e in ipairs(cluster) do e.of = #columns end
    cluster, columns = {}, {}
  end
  for _, e in ipairs(evs) do
    if cluster_end and e.a >= cluster_end then close() cluster_end = nil end
    local col
    for c, last in ipairs(columns) do if last <= e.a then col = c break end end
    col = col or #columns + 1
    columns[col] = e.b
    e.col = col
    cluster[#cluster + 1] = e
    cluster_end = math.max(cluster_end or e.b, e.b)
  end
  close()
  return evs
end

-- Dropping a dragged event: moved by days and minutes, or its end moved.
local function apply_move(i, m)
  if i.kind == "task" then -- Its due date, by as much.
    local due = plus_days(i.start, m.dday) + m.dmin * 60
    local back = keep_file(i.uid)
    calendar.save { uid = i.uid, due = due }
    remember("Move", back)
    return
  end
  if m.resize then
    local finish = math.max(i.start + SNAP * 60, (i.finish or i.start) + m.dmin * 60)
    ask(i, "Change", function(scope) change(i, { finish = finish }, "Change length", scope) end)
  else
    local start = plus_days(i.start, m.dday) + m.dmin * 60
    local finish = (i.finish or i.start) + (start - i.start)
    ask(i, "Move", function(scope) change(i, { start = start, finish = finish }, "Move", scope) end)
  end
end

local drag_origin
local function drag_event(i, key, resize, colw)
  return function(_, _, phase, sx, sy)
    if phase == "start" then
      drag_origin = { sx = sx, sy = sy }
      moving.value = { key = key, dmin = 0, dday = 0, resize = resize }
    elseif phase == "move" and drag_origin then
      local dmin = snap((sy - drag_origin.sy) / HOUR * 60)
      local dday = (resize or view.value ~= "week") and 0 or math.floor((sx - drag_origin.sx) / colw + 0.5)
      local m = moving.value
      if not m or m.dmin ~= dmin or m.dday ~= dday then
        moving.value = { key = key, dmin = dmin, dday = dday, resize = resize }
      end
    elseif phase == "end" then
      local m = moving.value
      moving.value, drag_origin = nil, nil
      if not m or (m.dmin == 0 and m.dday == 0) then open(i) return end -- A click.
      apply_move(i, m)
    end
  end
end

local function block(e, day0, colw)
  local i = e.item
  local key = (i.uid or "") .. ":" .. i.start
  local m = moving.value and moving.value.key == key and moving.value or nil
  local width = math.floor((colw - 6) / e.of)
  local x = 3 + (e.col - 1) * width
  local top = (e.a - day0) / 3600 * HOUR
  local height = (e.b - e.a) / 3600 * HOUR
  if m and m.resize then height = math.max(SNAP / 60 * HOUR, height + m.dmin / 60 * HOUR)
  elseif m then top, x = top + m.dmin / 60 * HOUR, x + m.dday * colw end
  local short = height < 44
  local finish = (i.finish or i.start) + ((m and m.resize) and m.dmin * 60 or 0)
  local start = i.start + ((m and not m.resize) and m.dmin * 60 or 0)
  if i.kind == "task" then -- Due at a time: its box and title, moved by dragging; no length.
    return Row {
      id = "block:" .. key, width = width - 2, height = math.max(20, height - 2), translate_x = x, translate_y = top,
      radius = style.round(8), clip = true, gap = 4, align = "center", padding = { 0, 6, 0, 2 },
      background = callia.alpha(i.color, m and 0.3 or 0.16), border = 1, border_color = callia.alpha(i.color, 0.5),
      cursor = editable and "grab" or "pointer", shadow = m and style.shadow_high or nil,
      hovered = { background = callia.alpha(i.color, 0.26) },
      on_click = not editable and function() open(i) end or nil,
      on_drag = editable and drag_event(i, key, false, colw) or nil,
      tick_box(i, "block:" .. key, 14),
      ui.text(title_of(i), { size = 12, weight = "medium", max_lines = 1, grow = 1,
                             color = i.done and style.on_variant or style.on_surface }),
      width > 110 and ui.text(clock(start), { size = 11, color = style.on_variant }) or false,
    }
  end
  return Column {
    id = "block:" .. key, width = width - 2, height = math.max(18, height - 2), translate_x = x, translate_y = top,
    radius = style.round(8), clip = true, background = bar_fill(i.color), cursor = editable and "grab" or "pointer",
    shadow = m and style.shadow_high or nil,
    hovered = { background = callia.mix(i.color, style.surface, 0.55) },
    on_click = not editable and function() open(i) end or nil,
    on_drag = editable and drag_event(i, key, false, colw) or nil,
    Row { grow = 1, self = "stretch", gap = 6, align = "stretch",
      Box { width = 3, background = i.color },
      Column { grow = 1, gap = 0, padding = { 3, 4, 0, 0 },
        ui.text(title_of(i), { size = 12, weight = "medium", max_lines = short and 1 or 2 }),
        not short and ui.text(clock(start) .. " – " .. clock(finish), { size = 11, color = style.on_variant }) or false,
      },
    },
    editable and Box { id = "resize:" .. key, height = 6, self = "stretch", cursor = "grab",
                       on_drag = drag_event(i, key, true, colw) } or false,
  }
end

local function timegrid()
  local days = view_days()
  local n = #days
  local list, problem = instances(days[1], next_day(days[n]))
  local gw = (screen.width or 1100) - SIDEBAR - 24
  local colw = math.floor((gw - GUTTER - 12) / n)
  ticks.format("%H:%M") -- The now line follows the minute.
  local now = os.time()

  -- The days' names, and the all-day row.
  local heads = { Box { width = GUTTER } }
  for k, t in ipairs(days) do
    local is_today = day_key(t) == day_key(now)
    heads[#heads + 1] = Column { width = colw, gap = 2, align = "center", padding = { 4, 0, 6, 0 },
      ui.text(os.date("%a", t):upper(), { size = 11, weight = "semibold", color = is_today and style.primary or style.on_variant }),
      Box { id = "head:" .. k, width = 36, height = 36, radius = style.round(18), justify = "center", align = "center", cursor = "pointer",
            background = is_today and style.primary or style.clear,
            hovered = not is_today and { background = callia.alpha(style.on_surface, 0.08) } or nil,
            on_click = function() set_anchor(t) show_view("day") end,
            ui.text(tostring(tonumber(os.date("%d", t))), { size = 18, weight = is_today and "bold" or "regular",
                    color = is_today and style.on_primary or style.on_surface }) } }
  end
  local slots = week_layout(days, list)
  local depth = 0
  for d = 1, n do for s in pairs(slots[d]) do depth = math.max(depth, s) end end
  local alldays = { Box { width = GUTTER, height = math.max(1, depth) * LINE + 4, justify = "center",
                          ui.text("all day", { size = 11, color = style.on_variant }) } }
  for d = 1, n do
    local rows = {}
    for s = 1, depth do
      local b = slots[d][s]
      rows[#rows + 1] = (b and b.titled) and chip_bar(b.item, "allday:" .. d .. ":" .. s, b.first, b.last, colw * b.span)
        or spacer("allgap:" .. d .. ":" .. s)
    end
    local t = days[d]
    alldays[#alldays + 1] = Column { width = colw, gap = 2, align = "start", padding = { 2, 0, 2, 0 },
      height = math.max(1, depth) * LINE + 4,
      on_click = editable and function()
        if double("allday:" .. d) then new_event(t, next_day(t), true) end
      end or nil,
      rows }
  end

  -- The hours.
  local labels = {}
  for h = 0, 23 do
    labels[#labels + 1] = Box { id = "hour:" .. h, width = GUTTER, height = HOUR, align = "start",
      h > 0 and ui.text(twelve and ((h % 12 == 0 and 12 or h % 12) .. (h < 12 and " am" or " pm")) or string.format("%02d:00", h),
                        { size = 10, color = style.on_variant, translate_y = -7, padding = { 0, 8, 0, 0 } }) or false }
  end
  local columns = {}
  for d, day0 in ipairs(days) do
    local day1 = next_day(day0)
    local layer = {}
    for h = 1, 23 do
      layer[#layer + 1] = Box { width = colw, height = 1, translate_y = h * HOUR,
                                background = callia.alpha(style.outline, 0.22) }
    end
    local mk = making.value
    if mk and mk.day == d then
      local a, b = math.min(mk.a, mk.b), math.max(mk.a, mk.b)
      if b > a then
        layer[#layer + 1] = Column { width = colw - 6, height = (b - a) / 60 * HOUR, translate_x = 3,
          translate_y = a / 60 * HOUR, radius = style.round(8), background = callia.alpha(style.primary, 0.3),
          border = 1, border_color = style.primary, padding = { 4, 6, 0, 6 },
          ui.text(clock(day0 + a * 60) .. " – " .. clock(day0 + b * 60), { size = 11, weight = "medium" }) }
      end
    end
    for _, e in ipairs(placed(list, day0, day1)) do layer[#layer + 1] = block(e, day0, colw) end
    if now >= day0 and now < day1 then
      local y = (now - day0) / 3600 * HOUR
      layer[#layer + 1] = Box { width = colw, height = 2, translate_y = y - 1, background = style.danger }
      layer[#layer + 1] = Box { width = 10, height = 10, radius = 5, translate_x = -5, translate_y = y - 5,
                                background = style.danger }
    end
    columns[#columns + 1] = Box {
      id = "column:" .. d, width = colw, height = 24 * HOUR, align = "start",
      background = day_key(day0) == day_key(now) and callia.alpha(style.primary, 0.03) or style.clear,
      cursor = "default",
      on_drag = editable and function(_, fy, phase)
        local minute = math.max(0, math.min(1440, snap(fy * 1440)))
        if phase == "start" then
          making.value = { day = d, a = minute, b = minute }
        elseif phase == "move" and making.value then
          if making.value.b ~= minute then making.value = { day = d, a = making.value.a, b = minute } end
        elseif phase == "end" then
          local m = making.value
          making.value = nil
          if not m then return end
          local a, b = math.min(m.a, m.b), math.max(m.a, m.b)
          if b - a < SNAP then -- A click: a double-click makes an hour there.
            if not double("slot:" .. d .. ":" .. math.floor(a / 60)) then return end
            a = math.floor(a / 60) * 60
            b = a + 60
          end
          local y, mo, dd = tonumber(os.date("%Y", day0)), tonumber(os.date("%m", day0)), tonumber(os.date("%d", day0))
          new_event(os.time { year = y, month = mo, day = dd, hour = 0, min = a },
                    os.time { year = y, month = mo, day = dd, hour = 0, min = b })
        end
      end or nil,
      layer,
    }
    columns[#columns + 1] = Box { width = 1, height = 24 * HOUR, background = callia.alpha(style.outline, 0.22) }
  end
  table.remove(columns)
  return Column {
    id = "week", grow = 1, align = "stretch", gap = 0, clip = true,
    background = style.container_lowest, radius = style.round(24), padding = { 6, 0, 0, 0 },
    problem and ui.text(problem, { size = 12, color = style.danger }) or false,
    Row { gap = 0, heads },
    Row { gap = 0, alldays },
    Box { height = 1, self = "stretch", background = callia.alpha(style.outline, 0.35) },
    Scroll { id = "hours", grow = 1, height = 0, gap = 0, fade = style.edge_fade,
      Row { gap = 0, align = "start", padding = { 8, 0, 8, 0 },
        Column { gap = 0, labels },
        columns } },
  }
end

local function header()
  local y, m, d = anchor_parts()
  local title, under
  if view.value == "month" then
    title, under = os.date("%B", midnight(y, m, 1)), tostring(y)
  elseif view.value == "week" then
    local days = view_days()
    local a, b = days[1], days[#days]
    title = os.date("%m", a) == os.date("%m", b) and (date("%-d", a) .. " – " .. date("%-d %B", b))
      or (date("%-d %b", a) .. " – " .. date("%-d %b", b))
    under = os.date("%Y", b) .. " · week " .. tonumber(os.date("%V", a))
  else
    local t = midnight(y, m, d)
    title, under = os.date("%A", t), date("%-d %B %Y", t)
  end
  return Row {
    height = HEADER, align = "center", gap = 8, padding = { 0, 4, 0, 8 },
    Column { grow = 1, gap = 0,
      ui.text(title, { size = 30, weight = "regular", max_lines = 1 }),
      ui.text(file_name and (under .. " · " .. file_name) or under, { size = 13, color = style.on_variant }),
    },
    ui.segmented { id = "views", value = view.value, small = true, on_change = show_view,
                   options = { { "month", "Month" }, { "week", "Week" }, { "day", "Day" } } },
    ui.button { "Today", kind = "outlined", id = "today", on_click = go_today },
    ui.toolbar {
      ui.icon_button { "chevron_left", id = "previous", on_click = function() go(-1) end },
      ui.icon_button { "chevron_right", id = "next", on_click = function() go(1) end },
    },
  }
end

local function agenda()
  local now = os.time()
  local from = midnight(today.year, today.month, today.day)
  local list = instances(from, next_day(from))
  local rows = {}
  for k, i in ipairs(list) do
    if k > 6 then break end
    rows[#rows + 1] = Row {
      id = "agenda:" .. k .. ":" .. (i.uid or ""), gap = 10, padding = { 6, 8, 6, 8 }, radius = style.round(12), align = "center",
      cursor = "pointer", hovered = { background = callia.alpha(style.on_surface, 0.08) },
      on_click = function() open(i) end,
      Box { width = 4, height = 30, radius = 2, background = i.color },
      Column { grow = 1, gap = 1,
        ui.text(title_of(i), { size = 13, weight = "medium", max_lines = 1 }),
        ui.text(i.all_day and "All day" or (clock(i.start) .. ((i.finish or i.start) > i.start and (" – " .. clock(i.finish)) or "")),
                { size = 11, color = (not i.all_day and i.start <= now and (i.finish or i.start) > now) and style.primary or style.on_variant }),
      },
    }
  end
  if #rows == 0 then
    rows[1] = ui.text("Nothing today", { size = 13, color = style.on_variant, padding = { 4, 8, 4, 8 } })
  end
  return Column { gap = 2, align = "stretch",
    ui.text(date("%A, %-d %B", now), { size = 13, weight = "semibold", color = style.primary, padding = { 0, 8, 6, 8 } }),
    rows,
  }
end

local function collections()
  if file then return false end
  local rows = {}
  for _, c in ipairs(calendar.collections) do
    local on = not is_hidden(c.id)
    rows[#rows + 1] = Row {
      id = "collection:" .. c.id, gap = 12, padding = { 8, 8, 8, 8 }, radius = style.round(12), align = "center", cursor = "pointer",
      hovered = { background = callia.alpha(style.on_surface, 0.08) },
      on_click = function() toggle(c.id) end,
      Box { width = 18, height = 18, radius = style.round(5), justify = "center", align = "center",
            background = on and c.color or style.clear, border = on and 0 or 2, border_color = c.color,
            animate = { background = style.soft },
            on and Icon { "check", size = 14, color = style.surface } or false },
      ui.text(c.name, { size = 13, grow = 1, max_lines = 1, color = on and style.on_surface or style.on_variant }),
    }
  end
  if #rows == 0 then
    rows[1] = ui.text("No calendars yet: folders in ~/.local/share/calendars", { size = 12, color = style.on_variant,
                                                                                  padding = { 4, 8, 4, 8 } })
  end
  rows[#rows + 1] = Row { id = "collection:tasks", gap = 12, padding = { 12, 8, 4, 8 }, align = "center",
    Icon { "task_alt", size = 18, color = style.on_variant },
    ui.text("Tasks with a date", { size = 13, grow = 1, max_lines = 1 }),
    ui.switch { id = "tasks:switch", on = show_tasks.value == "yes", small = true,
                on_change = function(on) show_tasks.value = on and "yes" or "no" end } }
  return Column { gap = 0, align = "stretch",
    ui.text("Calendars", { size = 13, weight = "semibold", color = style.on_variant, padding = { 0, 8, 6, 8 } }),
    rows,
  }
end

local function sidebar()
  return Column {
    width = SIDEBAR, self = "stretch", gap = 24, padding = { 14, 12, 12, 8 }, align = "stretch",
    Row { gap = 10, align = "center", padding = { 0, 8, 0, 8 }, height = 48,
      Box { width = 36, height = 36, radius = style.round(12), background = style.primary_container,
            justify = "center", align = "center",
            Icon { "calendar_month", size = 20, color = style.on_primary_container } },
      ui.text("Calendar", { size = 18, weight = "medium" }) },
    guarded.notice(), -- Files that can't be read: where they're seen.
    agenda(),
    collections(),
  }
end

-- The sheet: an item's details, or a day's list.
local function when(i)
  if i.all_day then
    local last = last_day(i)
    if day_key(last) ~= day_key(i.start) then
      return date("%a %-d %b", i.start) .. " – " .. date("%a %-d %b", last) .. " · all day"
    end
    return date("%A %-d %B", i.start) .. " · all day"
  end
  local finish = i.finish or i.start
  local text = date("%A %-d %B", i.start) .. " · " .. clock(i.start)
  if finish > i.start then
    text = text .. " – " .. (day_key(finish) ~= day_key(i.start) and (date("%a %-d %b ", finish)) or "") .. clock(finish)
  end
  return text
end

local function repeats(rule)
  if not rule then return nil end
  local freq = rule:match("FREQ=(%u+)")
  local every = tonumber(rule:match("INTERVAL=(%d+)") or "1")
  local names = { DAILY = { "day", "Daily" }, WEEKLY = { "week", "Weekly" }, MONTHLY = { "month", "Monthly" },
                  YEARLY = { "year", "Yearly" } }
  local n = names[freq]
  if not n then return "Repeats" end
  local text = every > 1 and ("Every " .. every .. " " .. n[1] .. "s") or n[2]
  local days = rule:match("BYDAY=([%w,%-]+)")
  if days and freq == "WEEKLY" then
    local full = { MO = "Mon", TU = "Tue", WE = "Wed", TH = "Thu", FR = "Fri", SA = "Sat", SU = "Sun" }
    local list = {}
    for d in days:gmatch("%a%a") do list[#list + 1] = full[d] end
    text = text .. " on " .. table.concat(list, ", ")
  end
  local count = rule:match("COUNT=(%d+)")
  if count then text = text .. ", " .. count .. " times" end
  local untl = rule:match("UNTIL=(%d%d%d%d)(%d%d)(%d%d)")
  if untl then
    local y, mo, d = rule:match("UNTIL=(%d%d%d%d)(%d%d)(%d%d)")
    text = text .. ", until " .. date("%-d %b %Y", os.time { year = y, month = mo, day = d, hour = 12 })
  end
  return text
end

local function detail_row(icon, text, id)
  if not text or text == "" then return false end
  return Row { id = id, gap = 16, align = "start", padding = { 4, 4, 4, 4 },
    Icon { icon, size = 20, color = style.on_variant },
    ui.text(text, { size = 14, grow = 1 }) }
end

local function collection_name(id)
  for _, c in ipairs(calendar.collections) do if c.id == id then return c.name end end
  return file_name or id
end

local function field(id, value, placeholder, on_submit, on_change, focus)
  return Row { height = 44, padding = { 0, 12, 0, 12 }, radius = style.round(12), align = "center",
               background = style.container_high, cursor = "text",
    Input { id = id, grow = 1, value = value or "", placeholder = placeholder, focus = focus,
            font = style.font, size = 14, color = style.on_surface, placeholder_color = style.on_variant,
            cursor_color = style.primary, on_submit = on_submit, on_change = on_change } }
end

local function calendar_chips(chosen, on_pick)
  local chips = {}
  for _, c in ipairs(event_collections()) do
    chips[#chips + 1] = ui.chip { c.name, id = "cal:" .. c.id, kind = "filter", selected = c.id == chosen,
                                  on_click = function() on_pick(c.id) end }
  end
  return Column { gap = 6, align = "start", chips }
end

local function label(text) return ui.text(text, { size = 12, weight = "semibold", color = style.on_variant }) end

local function ordinal(n)
  local last = n % 10
  local suffix = (n % 100 >= 11 and n % 100 <= 13) and "th" or last == 1 and "st" or last == 2 and "nd" or last == 3 and "rd" or "th"
  return n .. suffix
end

-- The usual ways to repeat from a start: { rule or false, "In words" }.
local function repeat_options(t)
  local d = os.date("*t", t)
  local codes = { "SU", "MO", "TU", "WE", "TH", "FR", "SA" }
  local code, name = codes[d.wday], os.date("%A", t)
  local nth = math.floor((d.day - 1) / 7) + 1
  local last = os.date("*t", t + 7 * 86400).month ~= d.month
  local words = { "first", "second", "third", "fourth", "fifth" }
  return {
    { false, "Doesn't repeat" },
    { "FREQ=DAILY", "Every day" },
    { "FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR", "Every weekday" },
    { "FREQ=WEEKLY;BYDAY=" .. code, "Every week on " .. name },
    { "FREQ=MONTHLY;BYMONTHDAY=" .. d.day, "Every month on the " .. ordinal(d.day) },
    { "FREQ=MONTHLY;BYDAY=" .. (last and "-1" or tostring(nth)) .. code,
      "Every month on the " .. (last and "last" or words[nth]) .. " " .. name },
    { "FREQ=YEARLY", "Every year on " .. date("%-d %B", t) },
  }
end

local function until_date(untl)
  local y, m, d = (untl or ""):match("^(%d%d%d%d)(%d%d)(%d%d)")
  return y and { year = tonumber(y), month = tonumber(m), day = tonumber(d) } or nil
end
local function until_of(day, all_day) -- The end of that day.
  local t = os.time { year = day.year, month = day.month, day = day.day, hour = 0 }
  if all_day then return os.date("%Y%m%d", t) end
  return os.date("!%Y%m%dT%H%M%SZ", next_day(t) - 1)
end

local function repeat_editor(id, t, rule, all_day, on_change)
  local base, count, untl = rule_parts(rule)
  local options = repeat_options(t)
  local now_label
  for _, o in ipairs(options) do if o[1] == (base or false) then now_label = o[2] end end
  now_label = now_label or ("Custom: " .. (repeats(base) or base))
  local rows = {
    Row { id = id .. ":repeat", height = 44, gap = 16, align = "center", padding = { 0, 8, 0, 4 }, radius = style.round(12),
          cursor = "pointer", hovered = { background = callia.alpha(style.on_surface, 0.08) },
          on_click = function() repeat_open.value = not repeat_open.value end,
      Icon { "repeat", size = 20, color = style.on_variant },
      ui.text(now_label, { size = 14, grow = 1, max_lines = 1 }),
      Icon { repeat_open.value and "expand_less" or "expand_more", size = 20, color = style.on_variant } },
  }
  if repeat_open.value then
    for k, o in ipairs(options) do
      local here = o[1] == (base or false)
      rows[#rows + 1] = Row { id = id .. ":option:" .. k, height = 36, padding = { 0, 8, 0, 40 }, radius = style.round(10),
        align = "center", cursor = "pointer",
        background = here and style.secondary_container or style.clear,
        hovered = not here and { background = callia.alpha(style.on_surface, 0.08) } or nil,
        on_click = function()
          repeat_open.value = false
          on_change(o[1] and rule_join(o[1], count, untl) or false)
        end,
        ui.text(o[2], { size = 13 }) }
    end
    rows[#rows + 1] = Box { padding = { 4, 0, 4, 36 },
      field(id .. ":custom", base or "", "Custom, as RRULE: FREQ=WEEKLY;INTERVAL=2", function(text)
        repeat_open.value = false
        on_change(text ~= "" and rule_join(text:upper(), count, untl) or false)
      end) }
  end
  if base then
    local ending = count and "count" or untl and "until" or "never"
    rows[#rows + 1] = Row { gap = 6, padding = { 4, 0, 0, 40 }, align = "center",
      ui.chip { "Forever", id = id .. ":never", kind = "filter", selected = ending == "never",
                on_click = function() on_change(rule_join(base)) end },
      ui.chip { count and (count .. " times") or "Times", id = id .. ":times", kind = "filter", selected = ending == "count",
                on_click = function() on_change(rule_join(base, count or 10)) end },
      ui.chip { untl and ("Until " .. date("%-d %b", os.time(until_date(untl) or os.date("*t")))) or "Until",
                id = id .. ":until", kind = "filter", selected = ending == "until",
                on_click = function()
                  on_change(rule_join(base, nil, untl or until_of(os.date("*t", plus_days(t, 30)), all_day)))
                end } }
    if ending == "count" then
      rows[#rows + 1] = Box { padding = { 4, 0, 0, 40 },
        ui.stepper { id = id .. ":count", value = count, min = 1, max = 999, small = true,
                     format = function(v) return v .. " times" end,
                     on_change = function(v) on_change(rule_join(base, v)) end } }
    elseif ending == "until" then
      rows[#rows + 1] = Box { padding = { 4, 0, 0, 24 },
        ui.date_picker { id = id .. ":date", value = until_date(untl),
                         on_change = function(v) on_change(rule_join(base, nil, until_of(v, all_day))) end } }
    end
  end
  return Column { gap = 2, align = "stretch", rows }
end

local function draft_sheet(d)
  local function set(key, value)
    local copy = {}
    for k, v in pairs(draft.value or {}) do copy[k] = v end
    copy[key] = value
    draft.value = copy
  end
  return ui.sheet {
    id = "sheet", title = "New event", width = 380,
    on_close = function() draft.value = nil end,
    field("draft:title", d.summary, "Title", commit_draft, function(text) set("summary", text) end, true),
    detail_row("schedule", when { start = d.start, finish = d.finish, all_day = d.all_day }, "draft:when"),
    Row { gap = 12, align = "center", padding = { 0, 4, 0, 4 },
      Icon { "wb_sunny", size = 20, color = style.on_variant },
      ui.text("All day", { size = 14, grow = 1 }),
      ui.switch { id = "draft:allday", on = d.all_day, on_change = function(on)
        local copy = {}
        for k, v in pairs(draft.value) do copy[k] = v end
        copy.all_day = on
        if on then
          local t = os.date("*t", d.start)
          copy.start = midnight(t.year, t.month, t.day)
          copy.finish = math.max(next_day(copy.start), copy.finish)
          if not d.all_day then copy.finish = next_day(copy.start) end
        end
        draft.value = copy
      end } },
    Scroll { grow = 1, height = 0, gap = 12, fade = style.edge_fade,
      Column { gap = 12, align = "stretch",
        repeat_editor("draft", d.start, d.rrule, d.all_day, function(rule) set("rrule", rule) end),
        reminders.editor { id = "draft", alarms = d.alarms, all_day = d.all_day,
                           default = collection_alarm(d.collection), on_change = function(list) set("alarms", list) end },
        field("draft:where", d.location, "Place", nil, function(text) set("location", text) end),
        field("draft:notes", d.notes, "Notes", nil, function(text) set("notes", text) end),
        label("Calendar"),
        calendar_chips(d.collection, function(id) set("collection", id) end) } },
    Row { gap = 8,
      ui.button { "Save", kind = "filled", icon = "check", id = "draft:save", on_click = commit_draft },
      ui.button { "Cancel", kind = "text", id = "draft:cancel", on_click = function() draft.value = nil end } },
  }
end

local function event_sheet(i)
  local m = calendar.item(i.uid) or i
  local uid = i.uid
  local function text_change(key, what, text)
    ask(i, what, function(scope) change(i, { [key] = text }, what, scope) end)
  end
  return ui.sheet {
    id = "sheet", title = i.recurring and "Repeating event" or "Event", width = 380,
    on_close = function() opened.value = nil end,
    field("edit:title:" .. uid .. ":" .. i.instance, i.summary, "Title", function(text)
      if text ~= (i.summary or "") then text_change("summary", "Rename", text ~= "" and text or "New event") end
    end),
    detail_row("schedule", when(i), "when"),
    Scroll { grow = 1, height = 0, gap = 12, fade = style.edge_fade,
      Column { gap = 12, align = "stretch",
        repeat_editor("edit:" .. uid, m.start or i.start, m.rrule, m.all_day, function(rule)
          if rule ~= (m.rrule or false) then edit("Repeat", { uid = uid, rrule = rule }) end
        end),
        reminders.editor { id = "edit:" .. uid, alarms = m.alarms, all_day = m.all_day,
                           default = collection_alarm(m.collection),
                           on_change = function(list) edit("Reminder", { uid = uid, alarms = list }) end },
        field("edit:where:" .. uid .. ":" .. i.instance, i.location, "Place", function(text)
          text_change("location", "Place", text ~= "" and text or false)
        end),
        field("edit:notes:" .. uid .. ":" .. i.instance, i.notes, "Notes", function(text)
          text_change("notes", "Notes", text ~= "" and text or false)
        end),
        label("Calendar"),
        calendar_chips(m.collection, function(id)
          if id ~= m.collection then edit("Calendar", { uid = uid, collection = id }) end
        end),
        ui.text("Return keeps what's typed", { size = 11, color = style.on_variant }) } },
    Row { gap = 8,
      ui.button { "Delete", kind = "danger", icon = "delete", id = "edit:delete", on_click = function() delete_event(i) end } },
  }
end

-- Which of a repeating event's.
local function question()
  local a = asking.value
  if not a then return false end
  local function pick(scope) return function() asking.value = nil a.act(scope) end end
  return Box { id = "ask", self = "stretch", grow = 1,
    ui.scrim { on_click = function() asking.value = nil end },
    Column { width = 380, padding = { 24, 20, 16, 20 }, gap = 6, radius = style.round(28), align = "stretch",
             background = style.container_high, shadow = style.shadow_high, on_click = function() end,
             enter = { opacity = 0, scale = 0.94 }, animate = { opacity = style.soft, scale = style.quick },
      ui.text(a.title .. " a repeating event", { size = 22, padding = { 0, 4, 4, 4 } }),
      ui.text("It happens more than once. Which of them?", { size = 13, color = style.on_variant, padding = { 0, 4, 8, 4 } }),
      ui.row { id = "ask:one", title = "This event", leading = Icon { "event", size = 20, color = style.on_variant },
               on_click = pick("one") },
      ui.row { id = "ask:following", title = "This and the ones after it",
               leading = Icon { "arrow_forward", size = 20, color = style.on_variant }, on_click = pick("following") },
      ui.row { id = "ask:all", title = "All of them", leading = Icon { "event_repeat", size = 20, color = style.on_variant },
               on_click = pick("all") },
      Row { justify = "end", padding = { 8, 0, 0, 0 },
        ui.button { "Cancel", kind = "text", id = "ask:cancel", on_click = function() asking.value = nil end } } } }
end

local function sheet()
  if draft.value then return draft_sheet(draft.value) end
  local i = opened.value
  if i and editable and i.kind == "event" and i.uid then return event_sheet(i) end
  if i then
    return ui.sheet {
      id = "sheet", title = i.kind == "task" and "Task" or "Event", width = 380,
      on_close = function() opened.value = nil end,
      Row { gap = 14, align = "start", padding = { 4, 4, 4, 4 },
        Box { padding = { 5, 0, 0, 0 }, Box { width = 18, height = 18, radius = style.round(5), background = i.color } },
        ui.text(title_of(i), { size = 22, weight = "medium", grow = 1 }) },
      detail_row("schedule", i.kind == "task" and ("Due " .. when(i)) or when(i), "when"),
      detail_row("repeat", repeats(i.rrule), "repeats"),
      detail_row("location_on", i.location, "where"),
      detail_row("notes", i.notes, "notes"),
      detail_row(i.done and "task_alt" or "radio_button_unchecked", i.kind == "task" and (i.done and "Done" or "Not done") or nil, "done"),
      detail_row("label", (i.categories and #i.categories > 0) and table.concat(i.categories, ", ") or nil, "tags"),
      detail_row("calendar_today", collection_name(i.collection), "collection"),
      (editable and i.kind == "task" and i.uid) and Row { gap = 8, padding = { 12, 0, 0, 0 },
        ui.button { i.done and "Not done" or "Done", kind = "tonal", icon = i.done and "undo" or "check", id = "task:done",
                    on_click = function() tick_task(i) opened.value = nil end },
        ui.button { "Open in Tasks", kind = "text", icon = "open_in_new", id = "task:open",
                    on_click = function() apps.run("callia app todo '" .. i.uid:gsub("'", "'\\''") .. "'") end } } or false,
    }
  end
  local t = day_opened.value
  if t then
    local rows = {}
    for k, i in ipairs(instances(t, next_day(t))) do
      rows[#rows + 1] = ui.row {
        id = "dayitem:" .. k .. ":" .. (i.uid or ""), title = title_of(i),
        subtitle = i.all_day and "All day" or (clock(i.start) .. ((i.finish or i.start) > i.start and (" – " .. clock(i.finish)) or "")),
        leading = Box { width = 12, height = 12, radius = 6, background = i.color },
        on_click = function() open(i) end,
      }
    end
    return ui.sheet {
      id = "sheet", title = date("%A %-d %B", t), width = 380,
      on_close = function() day_opened.value = nil end,
      Column { gap = 2, align = "stretch", rows },
    }
  end
  return false
end

return Window {
  title = file_name and (file_name .. " · Calendar") or "Calendar",
  app_id = "callia.cal",
  size = { 1100, 760 },
  min_size = { 760, 540 },
  on_key = ui.keys {
    ["ctrl+q"] = callia.quit, ["ctrl+w"] = callia.quit,
    Left = function() go(-1) end, Right = function() go(1) end,
    Page_Up = function() go(-1) end, Page_Down = function() go(1) end,
    t = go_today, Home = go_today,
    m = function() show_view("month") end, w = function() show_view("week") end, d = function() show_view("day") end,
    ["ctrl+z"] = undo,
    Delete = function()
      local i = opened.value
      if editable and i and i.kind == "event" and i.uid then delete_event(i) else return false end
    end,
    Escape = function()
      if asking.value then asking.value = nil
      elseif moving.value or making.value then moving.value, making.value = nil, nil
      elseif draft.value then draft.value = nil
      elseif opened.value or day_opened.value then opened.value, day_opened.value = nil, nil
      else return false end
    end,
  },

  Box { self = "stretch",
    Row {
      self = "stretch", background = style.window, align = "stretch", padding = { 12, 12, 12, 0 },
      sidebar,
      Column { grow = 1, align = "stretch", gap = 0, padding = { 0, 0, 0, 0 },
        header,
        function() return view.value == "month" and grid() or timegrid() end,
      },
    },
    sheet,
    question,
    toasts.view(),
  },
}
