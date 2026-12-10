-- The clock's panel: drops from the bar's clock (or `callia msg calendar
-- toggle`). The month, its days with something on marked by a dot, and the
-- agenda of today and tomorrow: events and the tasks due, from the calendar
-- service (cal and todo's store).
--
-- The arrows move the month (or scroll over it), the date goes back to
-- today. A click on a day shows its agenda in place of today's; a second
-- click, or a click on an event, opens cal at that day; a task opens todo.
-- A click outside or Escape closes it; once clicked, Left and Right move
-- the day and Return opens cal.

local place = require("barlayout").panel()
local ui = require "ui"
local timefmt = require "timefmt"
local conf = require "conf"
local font = style.font

local width = 344
local pad = 16
local inner = width - 2 * pad
local cell = math.floor(inner / 7)

local sunday_first = timefmt.sunday_first() -- [clock], lib/timefmt.lua.
local twelve = timefmt.twelve()

local open = state(false)
callia.on_change(function() return open.value end, function(on) if on then ui.only("calendar") end end)
local shown = state(nil)  -- The month shown, as { year, month }; nil: this one.
local picked = state(nil) -- The day picked, "YYYY-MM-DD"; nil: today.

local function midnight(y, m, d) return os.time { year = y, month = m, day = d, hour = 0 } end
local function day_key(t) return os.date("%Y-%m-%d", t) end
local function next_day(t) local d = os.date("*t", t) return midnight(d.year, d.month, d.day + 1) end
local function date(pattern, t) -- os.date with %-d, which Lua's doesn't take.
  return (os.date((pattern:gsub("%%%-d", tostring(tonumber(os.date("%d", t))))), t))
end

local origin = state(nil) -- The clock's place (ui.origin): it opens under it and grows out of it.
place.follow(function() return origin.value end, width, "card")

local function show(on)
  if on and not open.value then shown.value, picked.value = nil, nil end
  open.value = on
end

callia.on_message(function(what, ...)
  if (what == "toggle" or what == "show") and not open.value then origin.value = ui.origin(...) end
  if what == "toggle" then show(not open.value)
  elseif what == "show" then show(true)
  elseif what == "hide" then show(false) end
end)

local function month_shown()
  clock.format("%d") -- Again as the day turns.
  local s = shown.value
  if s then return s[1], s[2] end
  local now = os.date("*t")
  return now.year, now.month
end
local function move_month(by)
  local y, m = month_shown()
  local t = os.date("*t", midnight(y, m + by, 1))
  shown.value = { t.year, t.month }
end

-- cal at a day (its day view), or todo.
local function open_cal(key)
  show(false)
  apps.run("callia app cal " .. (key or day_key(os.time())))
end
local function open_todo()
  show(false)
  apps.run("callia app todo")
end

local function label(text, size, color, weight, extra)
  local t = { text, font = font .. (weight and (":" .. weight) or ""), size = size, color = color }
  for k, v in pairs(extra or {}) do t[k] = v end
  return Text(t)
end

-- What's on each day of the 6 weeks shown: { [key] = { colors } }.
local function marks(from, to)
  local by = {}
  local function add(key, color)
    local list = by[key]
    if not list then list = {} by[key] = list end
    for _, c in ipairs(list) do if c == color then return end end
    if #list < 3 then list[#list + 1] = color end
  end
  for _, i in ipairs(calendar.range(from, to)) do
    if i.kind == "event" and i.start then
      local t, last = i.start, (i.finish and i.finish > i.start) and i.finish - 1 or i.start
      while t <= last and t < to do
        add(day_key(t), i.color)
        local d = os.date("*t", t)
        t = midnight(d.year, d.month, d.day + 1)
      end
    end
  end
  for _, i in ipairs(calendar.tasks { done = false }) do
    if i.due and i.due >= from and i.due < to then add(day_key(i.due), i.color) end
  end
  return by
end

local function header()
  local y, m = month_shown()
  local now = os.time()
  local function arrow(id, icon, by)
    return Box { id = id, width = 36, height = 36, radius = style.round(18), cursor = "pointer",
                 hovered = { background = callia.alpha(style.on_surface, 0.08) }, pressed = style.squeeze(18, 0.9),
                 animate = { background = style.soft, scale = style.quick },
                 on_click = function() move_month(by) end,
                 Icon { icon, size = 20, color = style.on_variant } }
  end
  return Row { gap = 4, align = "center", padding = { 0, 0, 0, 4 },
    Column { gap = 0, grow = 1, id = "today", cursor = "pointer",
             on_click = function() shown.value, picked.value = nil, nil end,
      label(date("%A", now), 13, style.primary, "semibold"),
      label(date("%-d %B %Y", now), 20, style.on_surface, "semibold") },
    arrow("month:back", "chevron_left", -1),
    label(os.date("%b", midnight(y, m, 1)), 13, style.on_variant, "semibold", { width = 34, align = "center" }),
    arrow("month:on", "chevron_right", 1) }
end

local function grid()
  local y, m = month_shown()
  local first = midnight(y, m, 1)
  local back = (tonumber(os.date("%w", first)) - (sunday_first and 0 or 1)) % 7
  local start = midnight(y, m, 1 - back)
  local finish = midnight(y, m, 1 - back + 42)
  local by = marks(start, finish)
  local today = day_key(os.time())
  local chosen = picked.value or today
  local heads = { gap = 0 }
  for k = 0, 6 do
    heads[#heads + 1] = label(os.date("%a", midnight(y, m, 1 - back + k)):sub(1, 2), 11, style.on_variant, "semibold",
                              { width = cell, align = "center" })
  end
  local rows = { gap = 2, align = "start", Row(heads),
                 on_scroll = function(steps) move_month(steps > 0 and 1 or -1) end }
  local t = start
  for _ = 1, 6 do
    local row = { gap = 0 }
    for _ = 1, 7 do
      local key = day_key(t)
      local d = os.date("*t", t)
      local here = d.month == m
      local is_today, is_picked = key == today, key == chosen and key ~= today
      local dots = { gap = 3, justify = "center", height = 4 }
      for _, c in ipairs(by[key] or {}) do
        dots[#dots + 1] = Box { width = 4, height = 4, radius = 2, background = is_today and style.on_primary or c }
      end
      row[#row + 1] = Column {
        id = "day:" .. key, width = cell, height = cell, gap = 1, align = "center", justify = "center",
        radius = style.round(cell / 2), cursor = "pointer",
        background = is_today and style.primary or is_picked and style.secondary_container or style.clear,
        hovered = not is_today and { background = callia.alpha(style.on_surface, 0.08) } or nil,
        animate = { background = style.soft },
        on_click = function()
          -- The state now, not as built: the handler can outlive a rebuild.
          if key == (picked.value or day_key(os.time())) then open_cal(key) else picked.value = key end
        end,
        label(tostring(d.day), 14, is_today and style.on_primary or here and style.on_surface
                                     or callia.alpha(style.on_variant, 0.6), is_today and "bold" or nil),
        Row(dots) }
      t = next_day(t)
    end
    rows[#rows + 1] = Row(row)
  end
  return Column(rows)
end

local function hm(t)
  return twelve and (os.date("%I:%M", t):gsub("^0", "") .. os.date(" %p", t):lower()) or os.date("%H:%M", t)
end

-- A day's events and due tasks, in order: all day first, then by time.
local function agenda_of(day)
  local from, to = day, next_day(day)
  local list = {}
  for _, i in ipairs(calendar.range(from, to)) do
    if i.kind == "event" then list[#list + 1] = i end
  end
  for _, i in ipairs(calendar.tasks { done = false }) do
    if i.due and i.due >= from and i.due < to then list[#list + 1] = i end
  end
  table.sort(list, function(a, b)
    local ka = (a.all_day or (a.kind == "task" and os.date("%H%M", a.due) == "0000")) and -1 or (a.start or a.due)
    local kb = (b.all_day or (b.kind == "task" and os.date("%H%M", b.due) == "0000")) and -1 or (b.start or b.due)
    if ka ~= kb then return ka < kb end
    return (a.summary or "") < (b.summary or "")
  end)
  return list
end

local function entry(i, key, n)
  local task = i.kind == "task"
  local time
  if task then time = os.date("%H%M", i.due) == "0000" and "Due" or ("Due " .. hm(i.due))
  elseif i.all_day then time = "All day"
  else time = hm(i.start) .. (i.finish and i.finish > i.start and (" – " .. hm(i.finish)) or "") end
  local now = os.time()
  local past = not task and not i.all_day and (i.finish or i.start) < now
  local current = not task and not i.all_day and i.start <= now and (i.finish or i.start) > now
  return Row {
    id = "item:" .. key .. ":" .. n, gap = 10, padding = { 8, 10 }, radius = style.round(14), align = "center",
    cursor = "pointer", opacity = past and 0.55 or 1,
    background = current and callia.alpha(i.color, 0.16) or style.clear,
    hovered = { background = callia.alpha(style.on_surface, 0.07) },
    animate = { background = style.soft },
    on_click = function() if task then open_todo() else open_cal(key) end end,
    task and Icon { "radio_button_unchecked", size = 18, color = i.color }
      or Box { width = 4, height = 32, radius = 2, background = i.color },
    Column { gap = 0, grow = 1,
      label(i.summary ~= nil and i.summary ~= "" and i.summary or "(No title)", 14, style.on_surface, "medium",
            { max_lines = 1 }),
      label(time .. (i.location and i.location ~= "" and (" · " .. i.location) or ""), 12, style.on_variant, nil,
            { max_lines = 1 }) } }
end

local function agenda()
  clock.format("%H:%M") -- Past ones fade as the minutes go.
  local today = midnight(os.date("*t").year, os.date("*t").month, os.date("*t").day)
  local days
  if picked.value and picked.value ~= day_key(today) then
    local y, m, d = picked.value:match("(%d+)-(%d+)-(%d+)")
    local t = midnight(tonumber(y), tonumber(m), tonumber(d))
    days = { { t, date("%A, %-d %B", t) } }
  else
    days = { { today, "Today" }, { next_day(today), "Tomorrow" } }
  end
  local column = { gap = 4, align = "stretch" }
  for _, day in ipairs(days) do
    local key = day_key(day[1])
    local list = agenda_of(day[1])
    column[#column + 1] = Row { gap = 8, align = "center", padding = { 8, 4, 2, 4 },
      label(day[2], 13, style.primary, "semibold", { grow = 1 }),
      #list > 0 and label(#list == 1 and "1 thing" or (#list .. " things"), 12, style.on_variant) or false }
    if #list == 0 then
      column[#column + 1] = label("Nothing on", 13, style.on_variant, nil, { padding = { 4, 10 } })
    end
    for n, i in ipairs(list) do column[#column + 1] = entry(i, key, n) end
  end
  -- What the screen leaves under the month, header and buttons.
  return Scroll { id = "agenda", max_height = math.max(120, math.min(320, (screen.height or 900) - 560)), fade = style.edge_fade, Column(column) }
end

local function footer()
  return Row { gap = 8, justify = "end",
    ui.button { "Tasks", kind = "text", icon = "checklist", id = "open:todo", on_click = open_todo },
    ui.button { "Open calendar", kind = "tonal", icon = "calendar_month", id = "open:cal",
                on_click = function() open_cal(picked.value) end } }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = 0, -- Below the bar, which stays clickable; the bar closes it.
  output = "focused",
  keyboard = "on_demand",
  namespace = "callia-calendar",
  visible = function() return open.value end,
  on_key = function(key)
    if key == "Escape" then show(false) return true end
    if key == "Return" then open_cal(picked.value) return true end
    if key == "Left" or key == "Right" then
      local y, m, d = (picked.value or day_key(os.time())):match("(%d+)-(%d+)-(%d+)")
      local t = midnight(tonumber(y), tonumber(m), tonumber(d) + (key == "Left" and -1 or 1))
      picked.value = day_key(t)
      local s = os.date("*t", t)
      shown.value = { s.year, s.month }
      return true
    end
    return false
  end,

  Column {
    self = "stretch",
    -- Under the clock, wherever it is on the bar (lib/barlayout.lua).
    align = place.align, justify = place.justify, padding = place.padding,
    on_click = function() show(false) end,
    cursor = "default",
    Column(ui.motion("panel", {
      origin = function() return origin.value end, corner = place.corner,
      bottom = function() return place.corner().bottom ~= nil end,
    }, {
      id = "card", align = "start", -- While it grows, the content's corner shows.
      width = width, padding = pad, radius = style.round(28),
      background = style.panel,
      shadow = style.shadow_high,
      clip = true,
      on_click = function() end,
      -- The content at its own width, so it doesn't reflow as the card grows.
      Column {
        width = width - 2 * pad, gap = 12, align = "stretch",
        header,
        grid,
        Box { height = 1, background = style.outline_variant or callia.alpha(style.on_surface, 0.1) },
        agenda,
        footer,
      },
    })),
  },
}
