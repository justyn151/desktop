-- cal, the calendar: the month as a grid of days, events on it from the
-- calendar service (calendar.c: the folders under ~/.local/share/calendars,
-- one .ics per item, vdirsyncer's layout), so what a phone syncs in shows
-- at once. Run it with `callia app cal`, or from the launcher;
-- `callia app cal FILE.ics` shows a file's events, read only.
--
--   the month          a day's events as chips, all-day and multi-day ones
--                      as bars across the days, "+3 more" past what fits
--   the sidebar        today's agenda; the collections, each shown or hidden
--   moving             the arrows in the header, the wheel over the month,
--                      Left and Right (or Page Up and Down), T for today
--   an event           a click opens its details in a sheet (read only for
--                      now: editing comes with the week view)
--
-- callia.conf's [calendar]: week_start (monday or sunday), clock (24 or 12).

local ui = require "ui"
local conf = require "conf"

local sunday_first = conf.get("calendar", "week_start", "monday") == "sunday"
local twelve = tostring(conf.get("calendar", "clock", "24")) == "12"

local file = callia.args and callia.args[1] -- A .ics to show alone.
local file_name = file and file:match("[^/]+$")

local today = os.date("*t")
local start_month = string.format("%04d-%02d", today.year, today.month)
if file then -- A file opens at its first event.
  local all = calendar.file(file, 0, 4102444800)
  if all and all[1] then start_month = os.date("%Y-%m", all[1].start) end
end
local shown = callia.keep("cal.month", start_month)
local hidden = callia.keep("cal.hidden", "") -- Collections not shown, "|id|id|".
local opened = state(nil) -- The item in the sheet.
local day_opened = state(nil) -- The day in the sheet: its "+N more".

local function month() local y, m = shown.value:match("(%d+)-(%d+)") return tonumber(y), tonumber(m) end
local function go(by)
  local y, m = month()
  m = m + by
  y = y + (m > 12 and 1 or m < 1 and -1 or 0)
  m = (m - 1) % 12 + 1
  shown.value = string.format("%04d-%02d", y, m)
end
local function go_today()
  local now = os.date("*t")
  shown.value = string.format("%04d-%02d", now.year, now.month)
end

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
    if not is_hidden(i.collection) then list[#list + 1] = i end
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

local function open(i) day_opened.value = nil opened.value = i end

local function chip_timed(i, id, width)
  return Box { width = width, padding = { 0, 3, 0, 3 }, Row {
    id = id, width = width - 6, height = LINE - 2, align = "center", gap = 5, padding = { 0, 6, 0, 6 }, radius = 6,
    cursor = "pointer", clip = true,
    hovered = { background = callia.alpha(style.on_surface, 0.08) },
    on_click = function() open(i) end,
    Box { width = 7, height = 7, radius = 4, background = i.done and style.outline or i.color },
    ui.text(clock(i.start), { size = 11, color = style.on_variant }),
    ui.text(title_of(i), { size = 12, max_lines = 1, grow = 1, weight = "medium",
                          color = i.done and style.on_variant or style.on_surface }),
  } }
end

-- A bar's piece in one day: round where it starts and ends, titled where
-- it starts or where the week does.
local function chip_bar(i, id, first, last, width)
  local r = 6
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

-- One week: its bars in slots that line up across its days.
local function week_layout(days, list)
  local week_from, week_to = days[1], next_day(days[7])
  local bars, timed = {}, {}
  for d = 1, 7 do timed[d] = {} end
  for _, i in ipairs(list) do
    if spans(i) then
      if i.start < week_to and last_day(i) >= week_from then bars[#bars + 1] = i end
    elseif i.start >= week_from and i.start < week_to then
      for d = 1, 7 do
        if i.start >= days[d] and i.start < next_day(days[d]) then table.insert(timed[d], i) break end
      end
    end
  end
  table.sort(bars, function(a, b)
    if a.start ~= b.start then return a.start < b.start end
    return (a.finish or 0) > (b.finish or 0)
  end)
  local slots = {} -- slots[d][s] = { item, first, last, titled }
  for d = 1, 7 do slots[d] = {} end
  for _, i in ipairs(bars) do
    local c0, c1 = 1, 7
    for d = 1, 7 do
      if i.start < next_day(days[d]) then c0 = d break end
    end
    local finish = last_day(i)
    for d = 7, 1, -1 do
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
      id = "more:" .. key, height = LINE - 2, padding = { 0, 6, 0, 9 }, radius = 6, align = "center", cursor = "pointer",
      hovered = { background = callia.alpha(style.on_surface, 0.08) },
      on_click = function() opened.value = nil day_opened.value = t end,
      ui.text("+" .. more .. " more", { size = 12, weight = "semibold", color = style.on_variant }),
    }
  end
  local number = tonumber(os.date("%d", t))
  return Column {
    id = "day:" .. key, width = width, height = height, gap = 2, align = "start",
    padding = { 4, 0, 4, 0 },
    background = in_month and style.clear or callia.alpha(style.on_surface, 0.025),
    Row { height = 26, width = width, padding = { 0, 6, 0, 6 },
      Box {
        width = 26, height = 26, radius = 13, justify = "center", align = "center",
        background = is_today and style.primary or style.clear,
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

local function header()
  local y, m = month()
  local first = midnight(y, m, 1)
  return Row {
    height = HEADER, align = "center", gap = 8, padding = { 0, 4, 0, 8 },
    Column { grow = 1, gap = 0,
      ui.text(os.date("%B", first), { size = 30, weight = "regular" }),
      ui.text(file_name and (tostring(y) .. " · " .. file_name) or tostring(y), { size = 13, color = style.on_variant }),
    },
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
      id = "agenda:" .. k .. ":" .. (i.uid or ""), gap = 10, padding = { 6, 8, 6, 8 }, radius = 12, align = "center",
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
      id = "collection:" .. c.id, gap = 12, padding = { 8, 8, 8, 8 }, radius = 12, align = "center", cursor = "pointer",
      hovered = { background = callia.alpha(style.on_surface, 0.08) },
      on_click = function() toggle(c.id) end,
      Box { width = 18, height = 18, radius = 5, justify = "center", align = "center",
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

local function sheet()
  local i = opened.value
  if i then
    return ui.sheet {
      id = "sheet", title = i.kind == "task" and "Task" or "Event", width = 380,
      on_close = function() opened.value = nil end,
      Row { gap = 14, align = "start", padding = { 4, 4, 4, 4 },
        Box { padding = { 5, 0, 0, 0 }, Box { width = 18, height = 18, radius = 5, background = i.color } },
        ui.text(title_of(i), { size = 22, weight = "medium", grow = 1 }) },
      detail_row("schedule", i.kind == "task" and ("Due " .. when(i)) or when(i), "when"),
      detail_row("repeat", repeats(i.rrule), "repeats"),
      detail_row("location_on", i.location, "where"),
      detail_row("notes", i.notes, "notes"),
      detail_row(i.done and "task_alt" or "radio_button_unchecked", i.kind == "task" and (i.done and "Done" or "Not done") or nil, "done"),
      detail_row("label", (i.categories and #i.categories > 0) and table.concat(i.categories, ", ") or nil, "tags"),
      detail_row("calendar_today", collection_name(i.collection), "collection"),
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
    Escape = function()
      if opened.value or day_opened.value then opened.value, day_opened.value = nil, nil
      else return false end
    end,
  },

  Box { self = "stretch",
    Row {
      self = "stretch", background = style.window, align = "stretch", padding = { 12, 12, 12, 0 },
      sidebar,
      Column { grow = 1, align = "stretch", gap = 0, padding = { 0, 0, 0, 0 },
        header,
        grid,
      },
    },
    sheet,
  },
}
