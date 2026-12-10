-- todo, the to-do list: lists of tasks from the calendar service (each a
-- collection that holds tasks, under ~/.local/share/calendars, one .ics per
-- task), the same files cal reads, so a task with a due date shows on the
-- calendar too. Run it with `callia app todo`, or from the launcher.
--
--   the lists        smart ones at the top (Today, Upcoming: the next 7
--                    days, Overdue, All), then each list with how many are
--                    left; New list makes one (a folder, its collection.conf)
--   adding           the field at the top, in plain words: "buy milk
--                    tomorrow 17:00 #home !!" (a date or time, tags, !!! !!
--                    ! for priority); what it took shows under it as you
--                    type. Return adds and keeps the field
--   a task           its box ticks it (done tasks fold under Done, which
--                    Clear empties, a second click sure); a click selects
--                    it: its title turns into a field in place (Return
--                    keeps the new one, Escape the old) and the pane beside
--                    it has its due date (typed in words too), priority,
--                    tags, subtasks, notes, list, and Delete (with Undo)
--   sorting          by hand, by due date or by priority (the header's
--                    buttons); the smart lists by due date or priority
--   dragging         by its handle, sorted by hand: up and down to order
--                    the list (kept in X-DESK-ORDER, which other apps leave
--                    alone), onto a list in the sidebar to move it there
--
-- Keys: Ctrl+N adds, Escape lets go of the task, Ctrl+Q quits.

local ui = require "ui"
local reminders = require "reminders"

local ROW = 56 -- A task's row; its pitch is ROW + GAP.
local GAP = 2
local INDENT = 32 -- A subtask's.

local chosen = callia.keep("todo.list", "")
-- The built-in views' ids start with "/", which no list's folder name can
-- hold, so a list named "@today" isn't taken for the Today view. They were
-- "@today" and so on: a choice saved then is carried over.
do
  local old = chosen.value:match("^@(%a+)$")
  if old == "today" or old == "upcoming" or old == "overdue" or old == "all" then chosen.value = "/" .. old end
end
local sort = callia.keep("todo.sort", "hand") -- hand, due or priority.
local selected = state(nil) -- A task's uid.
local draft = state("") -- The add field's text.
local renaming = state("") -- The selected task's title as it's typed.
local done_open = callia.keep("todo.done_open", "no")
local clearing = state(false) -- Clear asked once.
local naming_list = state(false)
local list_draft = state("")
local drag = state(nil) -- { uid, from, dy, target, list }
local toasts = ui.toasts()
local guarded = require "guarded"
guarded.writes(toasts) -- A file changed outside asks before it's written over.
local tick -- Ticking a task (below).

local smart = {
  { "/today", "Today", "today" },
  { "/upcoming", "Upcoming", "date_range" },
  { "/overdue", "Overdue", "event_busy" },
  { "/all", "All", "inbox" },
}

local function midnight(t)
  local d = os.date("*t", t or os.time())
  return os.time { year = d.year, month = d.month, day = d.day, hour = 0 }
end
local function plus_days(t, n)
  local d = os.date("*t", t)
  return os.time { year = d.year, month = d.month, day = d.day + n, hour = 0 }
end

-- The collections that hold tasks: those that hold only tasks first, then
-- the calendars that take both.
local function lists()
  local only, both = {}, {}
  for _, c in ipairs(calendar.collections) do
    if c.tasks then table.insert(c.events and both or only, c) end
  end
  for _, c in ipairs(both) do only[#only + 1] = c end
  return only
end
local function list_named(id)
  for _, c in ipairs(lists()) do if c.id == id then return c end end
end

local function smart_of(id)
  for _, s in ipairs(smart) do if s[1] == id then return s end end
end

-- What the sidebar has chosen: a smart list ({ id, name, smart = true })
-- or a collection.
local function current()
  local s = smart_of(chosen.value)
  if s then return { id = s[1], name = s[2], smart = true } end
  local all = lists()
  for _, c in ipairs(all) do if c.id == chosen.value then return c end end
  return all[1]
end

local function tasks_of(id, done) return calendar.tasks { collection = id, done = done } end

-- Every task in the task lists.
local function every(done)
  local out, holds = {}, {}
  for _, c in ipairs(lists()) do holds[c.id] = true end
  for _, t in ipairs(calendar.tasks { done = done }) do
    if holds[t.collection] then out[#out + 1] = t end
  end
  return out
end

-- A smart list's tasks.
local function smart_tasks(id, done)
  local today, now = midnight(), os.time()
  local tomorrow = plus_days(today, 1)
  local out = {}
  for _, t in ipairs(every(done)) do
    local due = t.due
    local keep
    if id == "/all" then keep = true
    elseif not due then keep = false
    elseif id == "/today" then keep = due >= today and due < tomorrow
    elseif id == "/upcoming" then keep = due >= tomorrow and due < plus_days(today, 8)
    elseif id == "/overdue" then keep = (t.all_day and due < today) or (not t.all_day and due < now) end
    if keep then out[#out + 1] = t end
  end
  return out
end

local function find(uid)
  return uid and calendar.item(uid) or nil
end

-- Sorting: by hand (X-DESK-ORDER), by due date (none last), by priority
-- (1 high to 9, none last); ties by hand.
local function by(how)
  local function hand(a, b)
    if (a.order or 1e9) ~= (b.order or 1e9) then return (a.order or 1e9) < (b.order or 1e9) end
    return (a.summary or "") < (b.summary or "")
  end
  if how == "due" then
    return function(a, b)
      if (a.due or math.huge) ~= (b.due or math.huge) then return (a.due or math.huge) < (b.due or math.huge) end
      return hand(a, b)
    end
  elseif how == "priority" then
    return function(a, b)
      local pa, pb = (a.priority and a.priority > 0) and a.priority or 10, (b.priority and b.priority > 0) and b.priority or 10
      if pa ~= pb then return pa < pb end
      return hand(a, b)
    end
  end
  return hand
end
local function sorting()
  local list = current()
  if list and list.smart and sort.value == "hand" then return "due" end
  return sort.value
end

-- The rows shown: each top-level task and, right under it, its subtasks
-- ({ task, depth, children = { done, all } }). In a smart list each stands
-- on its own.
local function rows_of(tasks, list)
  table.sort(tasks, by(sorting()))
  if list.smart then
    local out = {}
    for _, t in ipairs(tasks) do out[#out + 1] = { task = t, depth = 0 } end
    return out
  end
  local present, children = {}, {}
  for _, t in ipairs(tasks) do present[t.uid] = true end
  for _, t in ipairs(tasks) do
    if t.parent and present[t.parent] then
      children[t.parent] = children[t.parent] or {}
      table.insert(children[t.parent], t)
    end
  end
  local out = {}
  for _, t in ipairs(tasks) do
    if not (t.parent and present[t.parent]) then
      out[#out + 1] = { task = t, depth = 0 }
      for _, c in ipairs(children[t.uid] or {}) do out[#out + 1] = { task = c, depth = 1 } end
    end
  end
  return out
end

-- How many subtasks a task has, done and all, in its list.
local function subtasks(t)
  local all, done = {}, 0
  for _, d in ipairs({ false, true }) do
    for _, c in ipairs(tasks_of(t.collection, d)) do
      if c.parent == t.uid then
        all[#all + 1] = c
        if c.done then done = done + 1 end
      end
    end
  end
  table.sort(all, by("hand"))
  return all, done
end

local function select(uid)
  local item = find(uid)
  selected.value = uid
  renaming.value = item and item.summary or ""
  if uid then callia.focus("rename:" .. uid) end
end

-- `callia app todo UID`: opened at that task, in its list (cal's and the
-- calendar panel's "Open in Tasks").
do
  local asked = callia.args and callia.args[1]
  local t = asked and find(asked)
  if t and t.collection then
    chosen.value = t.collection
    select(asked)
  end
end

local function next_order(collection)
  local last = 0
  for _, t in ipairs(tasks_of(collection, false)) do last = math.max(last, t.order or 0) end
  return last + 1
end

local function trim(text) return (text:gsub("^%s+", ""):gsub("%s+$", "")) end

local function add()
  local text = trim(draft.value)
  local list = current()
  if text == "" or not list then return end
  local p = calendar.parse(text)
  local collection = list.smart and (lists()[1] or {}).id or list.id
  if not collection then return end
  local due, all_day = p.due, p.all_day
  if not due and list.id == "/today" then due, all_day = midnight(), true end
  calendar.save { kind = "task", collection = collection, summary = p.title ~= "" and p.title or text,
                  due = due or false, all_day = all_day or false, priority = p.priority or false,
                  categories = p.tags, rrule = p.rrule or false, order = next_order(collection) }
  draft.value = ""
  callia.focus("add:input")
end

local function rename()
  local uid = selected.value
  local text = trim(renaming.value)
  if uid and text ~= "" then calendar.save { uid = uid, summary = text } end
end

-- What a task was, to put it back.
local function snapshot(t)
  return { uid = t.uid, kind = "task", collection = t.collection, summary = t.summary or "", notes = t.notes or false,
           done = t.done or false, order = t.order, due = t.due or false, all_day = t.all_day or false,
           priority = t.priority or false, categories = t.categories, parent = t.parent or false,
           rrule = t.rrule or false }
end

-- A task goes with its subtasks.
local function delete(uid)
  local t = find(uid)
  if not t then return end
  local kept = { snapshot(t) }
  for _, c in ipairs((subtasks(t))) do kept[#kept + 1] = snapshot(c) end
  for _, k in ipairs(kept) do calendar.delete(k.uid) end
  if selected.value == uid then selected.value = nil end
  toasts.show("Deleted “" .. (kept[1].summary ~= "" and kept[1].summary or "task") .. "”",
              { icon = "delete", action = "Undo", on_action = function() for _, k in ipairs(kept) do calendar.save(k) end end })
end

local function shown_tasks(list, done)
  if list.smart then return smart_tasks(list.id, done) end
  return tasks_of(list.id, done)
end

local function clear_done()
  local list = current()
  if not list then return end
  if not clearing.value then
    clearing.value = true
    callia.after(3, function() clearing.value = false end)
    return
  end
  clearing.value = false
  local gone = {}
  for _, t in ipairs(shown_tasks(list, true)) do
    gone[#gone + 1] = snapshot(t)
    calendar.delete(t.uid)
  end
  toasts.show("Cleared " .. #gone .. (#gone == 1 and " task" or " tasks"),
              { icon = "delete_sweep", action = "Undo", on_action = function()
                for _, t in ipairs(gone) do calendar.save(t) end
              end })
end

local function slug(name)
  local s = name:lower():gsub("[^%w]+", "-"):gsub("^%-+", ""):gsub("%-+$", "")
  if s == "" then s = "list" end
  local taken = {}
  for _, c in ipairs(calendar.collections) do taken[c.id] = true end
  local id, n = s, 2
  while taken[id] do id, n = s .. "-" .. n, n + 1 end
  return id
end

local function new_list()
  local name = trim(list_draft.value)
  naming_list.value = false
  list_draft.value = ""
  if name == "" then return end
  local id = slug(name)
  calendar.collection { id = id, name = name, holds = "tasks" }
  chosen.value = id
end

-- When, in words: Today, Tomorrow, Yesterday, a weekday this week, else
-- 15 Dec (with the year when it isn't this one); and the time if it has one.
local function when_text(t)
  if not t.due then return nil end
  local today = midnight()
  local day = midnight(t.due)
  local words
  if day == today then words = "Today"
  elseif day == plus_days(today, 1) then words = "Tomorrow"
  elseif day == plus_days(today, -1) then words = "Yesterday"
  elseif day > today and day < plus_days(today, 7) then words = os.date("%A", day)
  else
    words = tostring(tonumber(os.date("%d", day))) .. os.date(" %b", day)
    if os.date("%Y", day) ~= os.date("%Y") then words = words .. os.date(" %Y", day) end
  end
  if not t.all_day then words = words .. " " .. os.date("%H:%M", t.due) end
  return words
end
local function overdue(t)
  if not t.due or t.done then return false end
  if t.all_day then return t.due < midnight() end
  return t.due < os.time()
end

-- A rule in words: "Every day", "Every 2 weeks on Mon, Fri", "Every weekday".
local function repeat_words(rule)
  if not rule or rule == "" then return nil end
  local parts = {}
  for k, v in rule:gmatch("(%u+)=([^;]+)") do parts[k] = v end
  local units = { DAILY = "day", WEEKLY = "week", MONTHLY = "month", YEARLY = "year" }
  local unit = units[parts.FREQ]
  if not unit then return "Repeats" end
  local n = tonumber(parts.INTERVAL or "1") or 1
  if parts.BYDAY == "MO,TU,WE,TH,FR" and n == 1 then return "Every weekday" end
  local words = n == 1 and ("Every " .. unit) or ("Every " .. n .. " " .. unit .. "s")
  if parts.BYDAY then
    local names = { MO = "Mon", TU = "Tue", WE = "Wed", TH = "Thu", FR = "Fri", SA = "Sat", SU = "Sun" }
    local days = {}
    for d in parts.BYDAY:gmatch("[^,]+") do days[#days + 1] = names[d:sub(-2)] or d end
    words = words .. " on " .. table.concat(days, ", ")
  end
  if parts.COUNT then words = words .. ", " .. parts.COUNT .. " more" end
  return words
end

local priorities = { { 0, "None" }, { 9, "Low" }, { 5, "Medium" }, { 1, "High" } }
local function priority_level(p) -- 0 none, 1 low, 2 medium, 3 high.
  if not p or p == 0 then return 0 end
  if p <= 4 then return 3 end
  if p == 5 then return 2 end
  return 1
end
local function priority_color(level)
  return level == 3 and style.danger or level == 2 and style.tertiary or style.on_variant
end

-- Dragging: where the task would land, by the rows' pitch (each is ROW
-- high, GAP apart), and which list in the sidebar it's over, by where the
-- sidebar puts them (LIST_TOP down, LIST_PITCH apart; the smart lists
-- first, then a heading).
local LIST_TOP, LIST_HEIGHT, LIST_PITCH, SIDEBAR, HEADING = 90, 44, 48, 240, 36
local function list_top(k) return LIST_TOP + (#smart + k - 1) * LIST_PITCH + HEADING end
local function drag_update(sx, sy, count)
  local d = drag.value
  if not d then return end
  local list = current()
  local target = d.from + math.floor(d.dy / (ROW + GAP) + 0.5)
  target = math.max(1, math.min(count, target))
  local over_list
  if sx < SIDEBAR then
    for k, c in ipairs(lists()) do
      local top = list_top(k)
      if list and c.id ~= list.id and sy >= top and sy < top + LIST_HEIGHT then over_list = c.id end
    end
  end
  drag.value = { uid = d.uid, from = d.from, start = d.start, dy = d.dy, target = target, list = over_list, count = count }
end

-- Dropped: onto a list, it moves there (its subtasks with it); else the
-- top-level tasks are ordered again, the dragged one where it landed.
local function drop(rows)
  local d = drag.value
  drag.value = nil
  if not d then return end
  local list = current()
  if d.list then
    local t = find(d.uid)
    calendar.save { uid = d.uid, collection = d.list, order = next_order(d.list) }
    if t then for _, c in ipairs((subtasks(t))) do calendar.save { uid = c.uid, collection = d.list } end end
    local target = list_named(d.list)
    toasts.show("Moved to " .. (target and target.name or d.list), { icon = "drive_file_move" })
    return
  end
  if not list or list.smart or not d.target or d.target == d.from then return end
  local tops, moved, landing = {}, nil, nil
  for k, r in ipairs(rows) do
    if r.depth == 0 then
      if r.task.uid == d.uid then moved = r.task else tops[#tops + 1] = r.task end
    end
    if k == d.target then landing = r.depth == 0 and r.task.uid or r.task.parent end
  end
  if not moved then return end
  local at = #tops + 1
  for k, t in ipairs(tops) do
    if t.uid == landing then at = d.target > d.from and k + 1 or k break end
  end
  table.insert(tops, at, moved)
  for i, t in ipairs(tops) do
    if t.order ~= i then calendar.save { uid = t.uid, order = i } end
  end
end

local function shift_of(i)
  local d = drag.value
  if not d or not d.target or d.list then return 0 end
  if d.from < d.target and i > d.from and i <= d.target then return -(ROW + GAP) end
  if d.target < d.from and i >= d.target and i < d.from then return ROW + GAP end
  return 0
end

-- Ticking a task; a repeating one moves on to its next due date and stays
-- open, which a card says, with Undo.
tick = function(t, on)
  if not (on and t.rrule) then calendar.done(t.uid, on) return end
  local text, path = calendar.raw(t.uid)
  calendar.done(t.uid, true)
  local after = find(t.uid)
  if after and not after.done then
    local next_time = (when_text(after) or ""):gsub("^Today", "today"):gsub("^Tomorrow", "tomorrow")
    toasts.show("“" .. (t.summary or "Task") .. "” next " .. next_time,
                { icon = "event_repeat", action = "Undo", on_action = function()
                  if text then calendar.write_raw(path, text) end
                end })
  end
end

-- The line under a title: when, tags, subtasks, notes.
local function meta(t, list)
  local parts = { gap = 10, align = "center" }
  local w = when_text(t)
  if w then
    local late = overdue(t)
    parts[#parts + 1] = Row { gap = 3, align = "center",
      Icon { t.all_day and "event" or "schedule", size = 13, color = late and style.danger or style.on_variant },
      ui.text(w, { size = 12, color = late and style.danger or style.on_variant, weight = late and "semibold" or nil }),
      t.rrule and Icon { "repeat", size = 13, color = style.on_variant } or false,
      t.alarms and #t.alarms > 0 and Icon { "notifications", size = 13, color = style.on_variant } or false }
  end
  for _, tag in ipairs(t.categories or {}) do
    parts[#parts + 1] = ui.text("#" .. tag, { size = 12, color = style.primary })
  end
  if not t.parent then
    local all, done = subtasks(t)
    if #all > 0 then
      parts[#parts + 1] = Row { gap = 3, align = "center",
        Icon { "checklist", size = 13, color = style.on_variant },
        ui.text(done .. "/" .. #all, { size = 12, color = style.on_variant }) }
    end
  end
  if list.smart then
    local home = list_named(t.collection)
    if home then
      parts[#parts + 1] = Row { gap = 4, align = "center",
        Box { width = 6, height = 6, radius = 3, background = home.color },
        ui.text(home.name, { size = 12, color = style.on_variant }) }
    end
  end
  if t.notes and t.notes ~= "" then
    -- Cut short, so the flag after it stays in the row.
    parts[#parts + 1] = ui.text(t.notes, { size = 12, max_lines = 1, color = style.on_variant, max_width = 260 })
  end
  if #parts == 0 then return false end
  return Row(parts)
end

local function task_row(r, i, width, list, rows)
  local t = r.task
  local is_selected = selected.value == t.uid
  local dragged = drag.value and drag.value.uid == t.uid
  local can_drag = not t.done and not list.smart and r.depth == 0 and sorting() == "hand"
  local title
  if is_selected and not t.done then
    title = Input {
      id = "rename:" .. t.uid, grow = 1, value = renaming.value, font = style.font, size = 15,
      color = style.on_surface, cursor_color = style.primary, selection_color = callia.alpha(style.primary, 0.3),
      on_change = function(text) renaming.value = text end,
      on_submit = function() rename() selected.value = nil end,
    }
  else
    title = ui.text((t.summary and t.summary ~= "") and t.summary or "(No title)", {
      size = 15, max_lines = 1, grow = 1, color = t.done and style.on_variant or style.on_surface })
  end
  local level = priority_level(t.priority)
  return Row {
    id = "task:" .. t.uid, height = ROW, width = width - r.depth * INDENT, self = "end", align = "center", gap = 4,
    padding = { 0, 12, 0, 2 }, radius = style.round(16), cursor = "pointer", clip = true,
    background = dragged and style.container_high or is_selected and style.secondary_container or style.container_low,
    shadow = dragged and style.shadow_high or nil,
    translate_y = dragged and drag.value.dy or shift_of(i),
    scale = dragged and 1.02 or 1,
    animate = not dragged and { translate_y = style.quick, background = style.soft, scale = style.quick } or nil,
    hovered = not is_selected and { background = style.hover(style.container_low, style.on_surface) } or nil,
    on_click = function() if selected.value ~= t.uid then select(t.uid) end end,
    can_drag and Box {
      id = "handle:" .. t.uid, width = 24, height = ROW, justify = "center", align = "center", cursor = "grab",
      on_drag = function(_, _, phase, sx, sy)
        if phase == "start" then
          drag.value = { uid = t.uid, from = i, start = sy, dy = 0, target = i }
        elseif phase == "move" and drag.value then
          local d = drag.value
          drag.value = { uid = d.uid, from = d.from, start = d.start, dy = sy - d.start, target = d.target, list = d.list }
          drag_update(sx, sy, #rows)
        elseif phase == "end" then
          drop(rows)
        end
      end,
      Icon { "drag_indicator", size = 18, color = callia.alpha(style.on_variant, 0.6) },
    } or Box { width = 24 },
    ui.checkbox { id = "check:" .. t.uid, checked = t.done, on_change = function(on) tick(t, on) end },
    Column { grow = 1, gap = 2, justify = "center",
      title,
      meta(t, list),
    },
    -- High filled, medium and low outlined: the tones alone are close.
    level > 0 and not t.done and Icon { "flag", size = 18, fill = level == 3 and 1 or 0, color = priority_color(level) } or false,
  }
end

local function sidebar()
  local list = current()
  local function entry(id, name, icon_or_color, count, here, target, late)
    return Row {
      id = "list:" .. id, height = 44, gap = 12, padding = { 0, 14, 0, 14 }, radius = style.round(22), align = "center",
      cursor = "pointer",
      background = target and style.primary_container or here and style.secondary_container or style.clear,
      animate = { background = style.soft },
      hovered = not here and { background = callia.alpha(style.on_surface, 0.08) } or nil,
      on_click = function() chosen.value = id selected.value = nil end,
      icon_or_color:sub(1, 1) == "#" and Box { width = 10, height = 10, radius = 5, background = icon_or_color }
        or Icon { icon_or_color, size = 18, color = late and style.danger or here and style.on_secondary_container or style.on_variant },
      ui.text(name, { size = 14, grow = 1, max_lines = 1, weight = here and "semibold" or nil }),
      count > 0 and ui.text(tostring(count), { size = 12, color = late and style.danger or style.on_variant,
                                               weight = late and "semibold" or nil }) or false,
    }
  end
  local entries = {}
  for _, s in ipairs(smart) do
    local n = #smart_tasks(s[1], false)
    entries[#entries + 1] = entry(s[1], s[2], s[3], n, list and list.id == s[1], false, s[1] == "/overdue" and n > 0)
  end
  entries[#entries + 1] = Box { height = HEADING - 4, padding = { 14, 14, 0, 14 }, justify = "end",
    ui.text("Lists", { size = 12, weight = "semibold", color = style.on_variant }) }
  for _, c in ipairs(lists()) do
    entries[#entries + 1] = entry(c.id, c.name, c.color, #tasks_of(c.id, false), list and c.id == list.id,
                                  drag.value and drag.value.list == c.id)
  end
  if naming_list.value then
    entries[#entries + 1] = Row { height = 44, padding = { 0, 14, 0, 14 }, radius = style.round(22), align = "center", gap = 12,
      background = style.container_high,
      Icon { "list", size = 18, color = style.on_variant },
      Input { id = "newlist", grow = 1, value = list_draft.value, placeholder = "List name", focus = true,
              font = style.font, size = 14, color = style.on_surface, placeholder_color = style.on_variant,
              cursor_color = style.primary,
              on_change = function(text) list_draft.value = text end, on_submit = new_list } }
  end
  return Column {
    width = 240, self = "stretch", gap = 4, padding = { 14, 12, 12, 8 }, align = "stretch",
    Row { gap = 10, align = "center", padding = { 0, 8, 12, 8 }, height = 60,
      Box { width = 36, height = 36, radius = style.round(12), background = style.primary_container,
            justify = "center", align = "center",
            Icon { "task_alt", size = 20, color = style.on_primary_container } },
      ui.text("Tasks", { size = 18, weight = "medium" }) },
    Scroll { grow = 1, height = 0, fade = style.edge_fade,
      Column { gap = 4, align = "stretch",
        entries,
        Row { height = 44, gap = 12, padding = { 0, 14, 0, 14 }, radius = style.round(22), align = "center", cursor = "pointer",
          id = "newlist:button", hovered = { background = callia.alpha(style.on_surface, 0.08) },
          on_click = function() naming_list.value = true callia.focus("newlist") end,
          Icon { "add", size = 18, color = style.primary },
          ui.text("New list", { size = 14, color = style.primary, weight = "medium" }) },
        guarded.notice() } },
  }
end

-- A list's own reminder, for tasks with none (minutes before), or nil.
local function list_alarm(id)
  for _, c in ipairs(calendar.collections) do if c.id == id then return c.alarm end end
end

local function section(title, ...)
  return Column { gap = 6, align = "stretch",
    ui.text(title, { size = 12, weight = "semibold", color = style.on_variant }), ... }
end

local function field(id, value, placeholder, on_submit, icon, on_clear)
  return Row { height = 40, padding = { 0, on_clear and 4 or 12, 0, 12 }, radius = style.round(12), align = "center",
               gap = 8, background = style.container_high,
    icon and Icon { icon, size = 18, color = style.on_variant } or false,
    Input { id = id, grow = 1, value = value or "", placeholder = placeholder,
            font = style.font, size = 14, color = style.on_surface, placeholder_color = style.on_variant,
            cursor_color = style.primary, on_submit = on_submit },
    on_clear and ui.icon_button { "close", id = id .. ":clear", size = 32, on_click = on_clear } or false }
end

local function pane()
  local t = find(selected.value)
  if not t then return false end
  local moves = {}
  for _, c in ipairs(lists()) do
    moves[#moves + 1] = ui.chip { c.name, id = "move:" .. c.id, kind = "filter", selected = c.id == t.collection,
                                  on_click = function()
                                    calendar.save { uid = t.uid, collection = c.id }
                                    for _, s in ipairs((subtasks(t))) do calendar.save { uid = s.uid, collection = c.id } end
                                  end }
  end
  local tags = {}
  for k, tag in ipairs(t.categories or {}) do
    tags[#tags + 1] = ui.chip { "#" .. tag, id = "tag:" .. k, kind = "input", selected = true,
      on_remove = function()
        local left = {}
        for j, other in ipairs(t.categories) do if j ~= k then left[#left + 1] = other end end
        calendar.save { uid = t.uid, categories = left }
      end }
  end
  local due_chips = {}
  local today = midnight()
  for k, c in ipairs({ { "Today", today }, { "Tomorrow", plus_days(today, 1) },
                       { "Next week", plus_days(today, (8 - tonumber(os.date("%w", today))) % 7 == 0 and 7
                                                     or (8 - tonumber(os.date("%w", today))) % 7) } }) do
    due_chips[#due_chips + 1] = ui.chip { c[1], id = "due:" .. k, kind = "assist",
      on_click = function() calendar.save { uid = t.uid, due = c[2], all_day = true } end }
  end
  local subs = {}
  if not t.parent then
    for _, s in ipairs((subtasks(t))) do
      subs[#subs + 1] = Row { id = "sub:" .. s.uid, height = 36, gap = 8, align = "center",
        ui.checkbox { id = "subcheck:" .. s.uid, checked = s.done, on_change = function(on) calendar.done(s.uid, on) end },
        ui.text(s.summary or "", { size = 14, grow = 1, max_lines = 1, color = s.done and style.on_variant or style.on_surface }),
        ui.icon_button { "close", id = "subdel:" .. s.uid, size = 32, on_click = function() delete(s.uid) end } }
    end
  end
  local level = priority_level(t.priority)
  local level_value = ({ [0] = 0, 9, 5, 1 })[level]
  return Column {
    id = "pane", width = 320, self = "stretch", gap = 0, padding = { 16, 8, 16, 16 }, align = "stretch",
    background = style.container_low, radius = style.round(24),
    enter = { opacity = 0, translate_x = 24 }, animate = { opacity = style.soft, translate_x = style.quick },
    Row { align = "center", gap = 8, padding = { 0, 8, 8, 4 },
      ui.text(t.parent and "Subtask" or t.done and "Done" or "To do", { size = 13, weight = "semibold", color = style.primary, grow = 1 }),
      ui.icon_button { "close", id = "pane:close", on_click = function() selected.value = nil end } },
    Scroll { grow = 1, height = 0, fade = style.edge_fade,
      Column { gap = 18, align = "stretch", padding = { 0, 8, 0, 4 },
        ui.text((t.summary and t.summary ~= "") and t.summary or "(No title)", { size = 20, weight = "medium" }),
        section("Due",
          field("due:" .. t.uid .. ":" .. tostring(t.due), when_text(t) or "", "Type a day or time: fri 17:00",
                function(text)
                  if trim(text) == "" then calendar.save { uid = t.uid, due = false } return end
                  local p = calendar.parse(text)
                  if p.due then calendar.save { uid = t.uid, due = p.due, all_day = p.all_day } end
                end, "event", t.due and function() calendar.save { uid = t.uid, due = false } end or nil),
          Row { gap = 6, due_chips }),
        section("Repeat",
          field("repeat:" .. t.uid .. ":" .. tostring(t.rrule), repeat_words(t.rrule) or "",
                "every day, every 2 weeks, every mon…", function(text)
                  if trim(text) == "" then calendar.save { uid = t.uid, rrule = false } return end
                  local p = calendar.parse(text)
                  if p.rrule then
                    local f = { uid = t.uid, rrule = p.rrule }
                    if not t.due then f.due, f.all_day = p.due or midnight(), p.due and p.all_day or true end
                    calendar.save(f)
                  end
                end, "repeat", t.rrule and function() calendar.save { uid = t.uid, rrule = false } end or nil)),
        section("Reminder",
          t.due and reminders.editor { id = "remind:" .. t.uid, alarms = t.alarms, all_day = t.all_day,
                                       default = list_alarm(t.collection),
                                       on_change = function(list) calendar.save { uid = t.uid, alarms = list } end }
          or ui.text("A task with a due date can have one.", { size = 13, color = style.on_variant })),
        section("Priority",
          ui.segmented { id = "priority", value = level_value, small = true,
                         options = priorities,
                         on_change = function(v) calendar.save { uid = t.uid, priority = v ~= 0 and v or false } end }),
        section("Tags",
          #tags > 0 and Column { gap = 6, align = "start", tags } or false,
          field("tag:new:" .. t.uid .. ":" .. #(t.categories or {}), "", "Add a tag", function(text)
            local tag = trim(text):gsub("^#", "")
            if tag == "" then return end
            local all = {}
            for _, other in ipairs(t.categories or {}) do
              if other == tag then return end
              all[#all + 1] = other
            end
            all[#all + 1] = tag
            calendar.save { uid = t.uid, categories = all }
          end, "sell")),
        not t.parent and section("Subtasks",
          #subs > 0 and Column { gap = 0, align = "stretch", subs } or false,
          field("sub:new:" .. t.uid .. ":" .. #subs, "", "Add a subtask", function(text)
            local p = calendar.parse(trim(text))
            if p.title == "" then return end
            calendar.save { kind = "task", collection = t.collection, parent = t.uid, summary = p.title,
                            due = p.due or false, all_day = p.all_day or false, priority = p.priority or false,
                            categories = p.tags, order = next_order(t.collection) }
            callia.focus("sub:new:" .. t.uid .. ":" .. (#subs + 1))
          end, "subdirectory_arrow_right")) or false,
        section("Notes",
          field("notes:" .. t.uid, t.notes, "Add a note", function(text)
            calendar.save { uid = t.uid, notes = text ~= "" and text or false }
          end)),
        section("List", Column { gap = 6, align = "start", moves }) } },
    Row { gap = 8, padding = { 12, 8, 0, 4 },
      ui.button { t.done and "Not done" or "Done", kind = "tonal", icon = t.done and "undo" or "check",
                  id = "pane:done", on_click = function() tick(t, not t.done) end },
      ui.button { "Delete", kind = "danger", icon = "delete", id = "pane:delete", on_click = function() delete(t.uid) end } },
  }
end

-- What the add field took, under it as you type: the title, then a chip
-- for each part it read as a date, priority or tag.
local function preview()
  local text = trim(draft.value)
  if text == "" then return false end
  local p = calendar.parse(text)
  if #p.spans == 0 then return false end
  local chips = { gap = 8, align = "center", padding = { 0, 20, 0, 20 } }
  if p.due then
    chips[#chips + 1] = Row { gap = 4, align = "center", padding = { 0, 10 }, height = 26, radius = style.round(13),
      background = style.secondary_container,
      Icon { p.all_day and "event" or "schedule", size = 14, color = style.on_secondary_container },
      ui.text(when_text { due = p.due, all_day = p.all_day }, { size = 12, color = style.on_secondary_container, weight = "medium" }) }
  end
  if p.rrule then
    chips[#chips + 1] = Row { gap = 4, align = "center", padding = { 0, 10 }, height = 26, radius = style.round(13),
      background = style.secondary_container,
      Icon { "repeat", size = 14, color = style.on_secondary_container },
      ui.text(repeat_words(p.rrule), { size = 12, color = style.on_secondary_container, weight = "medium" }) }
  end
  if p.priority then
    local level = priority_level(p.priority)
    chips[#chips + 1] = Row { gap = 4, align = "center", padding = { 0, 10 }, height = 26, radius = style.round(13),
      background = callia.alpha(priority_color(level), 0.16),
      Icon { "flag", size = 14, fill = 1, color = priority_color(level) },
      ui.text(priorities[level + 1][2], { size = 12, color = priority_color(level), weight = "medium" }) }
  end
  for _, tag in ipairs(p.tags) do
    chips[#chips + 1] = Row { align = "center", padding = { 0, 10 }, height = 26, radius = style.round(13),
      background = callia.alpha(style.primary, 0.14),
      ui.text("#" .. tag, { size = 12, color = style.primary, weight = "medium" }) }
  end
  chips[#chips + 1] = ui.text(p.title ~= "" and ("“" .. p.title .. "”") or "", { size = 12, color = style.on_variant, max_lines = 1, grow = 1 })
  return Row(chips)
end

local function main()
  local list = current()
  if not list then
    return Column { grow = 1, self = "stretch", justify = "center", align = "center",
      ui.empty { icon = "checklist", title = "No lists yet", text = "Make one to put tasks in",
                 action = ui.button { "New list", kind = "filled", icon = "add", id = "first",
                                      on_click = function()
                                        calendar.collection { id = "todo", name = "Tasks", holds = "tasks" }
                                        chosen.value = "todo"
                                      end } } }
  end
  local open, done = shown_tasks(list, false), shown_tasks(list, true)
  local width = (screen.width or 880) - 240 - 24 - (find(selected.value) and 332 or 0) - 8
  local shown = rows_of(open, list)
  local rows = {}
  for i, r in ipairs(shown) do rows[#rows + 1] = task_row(r, i, width, list, shown) end
  if #open == 0 then
    local empty = {
      ["/today"] = { "wb_sunny", "Nothing due today", "Tasks due today show here" },
      ["/upcoming"] = { "date_range", "Nothing coming up", "Tasks due in the next 7 days show here" },
      ["/overdue"] = { "done_all", "Nothing overdue", "You're on top of things" },
    }
    local e = empty[list.id] or { "done_all", #done > 0 and "All done" or "Nothing here",
                                  #done > 0 and "Everything on this list is done" or "Add a task above" }
    rows[1] = Box { height = 160, width = width, justify = "center", align = "center",
      ui.empty { icon = e[1], title = e[2], text = e[3] } }
  end
  if #done > 0 and list.id ~= "/overdue" then
    local unfolded = done_open.value == "yes"
    rows[#rows + 1] = Row { id = "done:header", height = 44, width = width, align = "center", gap = 8,
      padding = { 0, 8, 0, 8 }, cursor = "pointer",
      on_click = function() done_open.value = unfolded and "no" or "yes" end,
      Icon { unfolded and "expand_more" or "chevron_right", size = 20, color = style.on_variant },
      ui.text("Done · " .. #done, { size = 13, weight = "semibold", color = style.on_variant, grow = 1 }),
      ui.button { clearing.value and "Clear them all?" or "Clear", kind = clearing.value and "danger" or "text",
                  id = "done:clear", size = "small", on_click = clear_done } }
    if unfolded then
      table.sort(done, function(a, b) return (a.completed or 0) > (b.completed or 0) end)
      for i, t in ipairs(done) do rows[#rows + 1] = task_row({ task = t, depth = 0 }, #shown + i, width, list, shown) end
    end
  end
  local sorts = list.smart and { { "due", "Due" }, { "priority", "Priority" } }
                or { { "hand", "My order" }, { "due", "Due" }, { "priority", "Priority" } }
  return Column { grow = 1, self = "stretch", gap = 8, align = "stretch",
    Row { height = 76, align = "center", padding = { 0, 8, 0, 8 }, gap = 12,
      Column { grow = 1, gap = 0,
        ui.text(list.name, { size = 30 }),
        ui.text(#open == 0 and "Nothing left" or (#open .. " left"), { size = 13, color = style.on_variant }) },
      ui.segmented { id = "sort", value = sorting(), small = true, options = sorts,
                     on_change = function(v) sort.value = v end } },
    Column { gap = 6, align = "stretch",
      Row { id = "add", height = 52, radius = style.round(26), padding = { 0, 18, 0, 16 }, gap = 12, align = "center",
            background = style.container_high, cursor = "text",
        Icon { "add", size = 22, color = style.primary },
        Input { id = "add:input", grow = 1, value = draft.value,
                placeholder = list.id == "/today" and "Add a task for today" or "Add a task: buy milk tomorrow 17:00 #home",
                font = style.font, size = 15,
                color = style.on_surface, placeholder_color = style.on_variant, cursor_color = style.primary,
                on_change = function(text) draft.value = text end, on_submit = add } },
      preview },
    Scroll { id = "tasks", grow = 1, height = 0, gap = GAP, fade = style.edge_fade, Column { gap = GAP, align = "end", rows } },
  }
end

return Window {
  title = "Tasks",
  app_id = "callia.todo",
  size = { 1040, 680 },
  min_size = { 700, 460 },
  on_key = ui.keys {
    ["ctrl+q"] = callia.quit, ["ctrl+w"] = callia.quit,
    ["ctrl+n"] = function() callia.focus("add:input") end,
    Escape = function()
      if drag.value then drag.value = nil
      elseif selected.value then selected.value = nil
      elseif naming_list.value then naming_list.value = false
      else return false end
    end,
  },

  Box { self = "stretch",
    Row {
      self = "stretch", background = style.window, align = "stretch", gap = 12, padding = { 12, 12, 12, 0 },
      sidebar,
      main,
      pane,
    },
    toasts.view(),
  },
}
