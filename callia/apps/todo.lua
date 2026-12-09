-- todo, the to-do list: lists of tasks from the calendar service (each a
-- collection that holds tasks, under ~/.local/share/calendars, one .ics per
-- task), the same files cal reads, so a task with a due date shows on the
-- calendar too. Run it with `callia app todo`, or from the launcher.
--
--   the lists        in the sidebar, with how many are left in each; New
--                    list makes one (a folder with its collection.conf)
--   adding           the field at the top: Return adds and keeps it
--   a task           its box ticks it (done tasks fold under Done, which
--                    Clear empties, a second click sure); a click selects
--                    it: its title turns into a field in place (Return
--                    keeps the new one, Escape the old) and the pane beside
--                    it has its notes, list, and Delete (with Undo)
--   dragging         by its handle: up and down to order the list (kept in
--                    X-DESK-ORDER, which other apps leave alone), onto a
--                    list in the sidebar to move it there
--
-- Keys: Ctrl+N adds, Escape lets go of the task, Ctrl+Q quits.

local ui = require "ui"

local ROW = 52 -- A task's row; its pitch is ROW + GAP.
local GAP = 2

local chosen = callia.keep("todo.list", "")
local selected = state(nil) -- A task's uid.
local draft = state("") -- The add field's text.
local renaming = state("") -- The selected task's title as it's typed.
local done_open = callia.keep("todo.done_open", "no")
local clearing = state(false) -- Clear asked once.
local naming_list = state(false)
local list_draft = state("")
local drag = state(nil) -- { uid, from, dy, target, list }
local toasts = ui.toasts()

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

local function current()
  local all = lists()
  for _, c in ipairs(all) do if c.id == chosen.value then return c end end
  return all[1]
end

local function tasks_of(id, done) return calendar.tasks { collection = id, done = done } end

local function find(uid)
  return uid and calendar.item(uid) or nil
end

local function select(uid)
  local item = find(uid)
  selected.value = uid
  renaming.value = item and item.summary or ""
  if uid then callia.focus("rename:" .. uid) end
end

local function add()
  local text = draft.value:gsub("^%s+", ""):gsub("%s+$", "")
  local list = current()
  if text == "" or not list then return end
  local open = tasks_of(list.id, false)
  local last = 0
  for _, t in ipairs(open) do last = math.max(last, t.order or 0) end
  calendar.save { kind = "task", collection = list.id, summary = text, order = last + 1 }
  draft.value = ""
  callia.focus("add:input")
end

local function rename()
  local uid = selected.value
  local text = renaming.value:gsub("^%s+", ""):gsub("%s+$", "")
  if uid and text ~= "" then calendar.save { uid = uid, summary = text } end
end

-- What a task was, to put it back.
local function snapshot(t)
  return { uid = t.uid, kind = "task", collection = t.collection, summary = t.summary or "", notes = t.notes or false,
           done = t.done or false, order = t.order, due = t.due or false, priority = t.priority or false,
           categories = t.categories }
end

local function delete(uid)
  local t = find(uid)
  if not t then return end
  local kept = snapshot(t)
  calendar.delete(uid)
  if selected.value == uid then selected.value = nil end
  toasts.show("Deleted “" .. (kept.summary ~= "" and kept.summary or "task") .. "”",
              { icon = "delete", action = "Undo", on_action = function() calendar.save(kept) end })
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
  for _, t in ipairs(tasks_of(list.id, true)) do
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
  local name = list_draft.value:gsub("^%s+", ""):gsub("%s+$", "")
  naming_list.value = false
  list_draft.value = ""
  if name == "" then return end
  local id = slug(name)
  calendar.collection { id = id, name = name, holds = "tasks" }
  chosen.value = id
end

-- Dragging: where the task would land, by the rows' pitch (each is ROW
-- high, GAP apart), and which list in the sidebar it's over, by where the
-- sidebar puts them (LIST_TOP down, LIST_PITCH apart).
local LIST_TOP, LIST_HEIGHT, LIST_PITCH, SIDEBAR = 90, 44, 48, 240
local function drag_update(sx, sy)
  local d = drag.value
  if not d then return end
  local list = current()
  local open = list and tasks_of(list.id, false) or {}
  local target = d.from + math.floor(d.dy / (ROW + GAP) + 0.5)
  target = math.max(1, math.min(#open, target))
  local over_list
  if sx < SIDEBAR then
    for k, c in ipairs(lists()) do
      local top = LIST_TOP + (k - 1) * LIST_PITCH
      if list and c.id ~= list.id and sy >= top and sy < top + LIST_HEIGHT then over_list = c.id end
    end
  end
  drag.value = { uid = d.uid, from = d.from, start = d.start, dy = d.dy, target = target, list = over_list }
end

local function drop()
  local d = drag.value
  drag.value = nil
  if not d then return end
  local list = current()
  if d.list then
    local last = 0
    for _, t in ipairs(tasks_of(d.list, false)) do last = math.max(last, t.order or 0) end
    calendar.save { uid = d.uid, collection = d.list, order = last + 1 }
    local name = d.list
    for _, c in ipairs(lists()) do if c.id == d.list then name = c.name end end
    toasts.show("Moved to " .. name, { icon = "drive_file_move" })
    return
  end
  if not list or not d.target or d.target == d.from then return end
  local open = tasks_of(list.id, false)
  local moved = table.remove(open, d.from)
  table.insert(open, d.target, moved)
  for i, t in ipairs(open) do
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

local function task_row(t, i, width)
  local is_selected = selected.value == t.uid
  local dragged = drag.value and drag.value.uid == t.uid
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
  return Row {
    id = "task:" .. t.uid, height = ROW, width = width, align = "center", gap = 4, padding = { 0, 12, 0, 2 },
    radius = style.round(16), cursor = "pointer", clip = true,
    background = dragged and style.container_high or is_selected and style.secondary_container or style.container_low,
    shadow = dragged and style.shadow_high or nil,
    translate_y = dragged and drag.value.dy or shift_of(i),
    scale = dragged and 1.02 or 1,
    animate = not dragged and { translate_y = style.quick, background = style.soft, scale = style.quick } or nil,
    hovered = not is_selected and { background = style.hover(style.container_low, style.on_surface) } or nil,
    on_click = function() if not is_selected then select(t.uid) end end,
    not t.done and Box {
      id = "handle:" .. t.uid, width = 24, height = ROW, justify = "center", align = "center", cursor = "grab",
      on_drag = function(_, _, phase, sx, sy)
        if phase == "start" then
          drag.value = { uid = t.uid, from = i, start = sy, dy = 0, target = i }
        elseif phase == "move" and drag.value then
          local d = drag.value
          drag.value = { uid = d.uid, from = d.from, start = d.start, dy = sy - d.start, target = d.target, list = d.list }
          drag_update(sx, sy)
        elseif phase == "end" then
          drop()
        end
      end,
      Icon { "drag_indicator", size = 18, color = callia.alpha(style.on_variant, 0.6) },
    } or Box { width = 24 },
    ui.checkbox { id = "check:" .. t.uid, checked = t.done, on_change = function(on) calendar.done(t.uid, on) end },
    Column { grow = 1, gap = 1, justify = "center",
      title,
      (t.notes and t.notes ~= "" and not is_selected) and
        ui.text(t.notes, { size = 12, max_lines = 1, color = style.on_variant }) or false,
    },
    t.due and ui.text(os.date("%d %b", t.due), { size = 12, color = (not t.done and t.due < os.time()) and style.danger or style.on_variant }) or false,
  }
end

local function sidebar()
  local list = current()
  local entries = {}
  for _, c in ipairs(lists()) do
    local left = #tasks_of(c.id, false)
    local here = list and c.id == list.id
    local target = drag.value and drag.value.list == c.id
    entries[#entries + 1] = Row {
      id = "list:" .. c.id, height = 44, gap = 12, padding = { 0, 14, 0, 14 }, radius = 22, align = "center",
      cursor = "pointer",
      background = target and style.primary_container or here and style.secondary_container or style.clear,
      animate = { background = style.soft },
      hovered = not here and { background = callia.alpha(style.on_surface, 0.08) } or nil,
      on_click = function() chosen.value = c.id selected.value = nil end,
      Box { width = 10, height = 10, radius = 5, background = c.color },
      ui.text(c.name, { size = 14, grow = 1, max_lines = 1, weight = here and "semibold" or nil }),
      left > 0 and ui.text(tostring(left), { size = 12, color = style.on_variant }) or false,
    }
  end
  if naming_list.value then
    entries[#entries + 1] = Row { height = 44, padding = { 0, 14, 0, 14 }, radius = 22, align = "center", gap = 12,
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
    entries,
    Row { height = 44, gap = 12, padding = { 0, 14, 0, 14 }, radius = 22, align = "center", cursor = "pointer",
      id = "newlist:button", hovered = { background = callia.alpha(style.on_surface, 0.08) },
      on_click = function() naming_list.value = true callia.focus("newlist") end,
      Icon { "add", size = 18, color = style.primary },
      ui.text("New list", { size = 14, color = style.primary, weight = "medium" }) },
  }
end

local function pane()
  local t = find(selected.value)
  if not t then return false end
  local moves = {}
  for _, c in ipairs(lists()) do
    moves[#moves + 1] = ui.chip { c.name, id = "move:" .. c.id, kind = "filter", selected = c.id == t.collection,
                                  on_click = function() calendar.save { uid = t.uid, collection = c.id } end }
  end
  return Column {
    id = "pane", width = 300, self = "stretch", gap = 18, padding = { 20, 20, 20, 20 }, align = "stretch",
    background = style.container_low, radius = style.round(24),
    enter = { opacity = 0, translate_x = 24 }, animate = { opacity = style.soft, translate_x = style.quick },
    Row { align = "center", gap = 8,
      ui.text(t.done and "Done" or "To do", { size = 13, weight = "semibold", color = style.primary, grow = 1 }),
      ui.icon_button { "close", id = "pane:close", on_click = function() selected.value = nil end } },
    ui.text((t.summary and t.summary ~= "") and t.summary or "(No title)", { size = 20, weight = "medium" }),
    Column { gap = 6, align = "stretch",
      ui.text("Notes", { size = 12, weight = "semibold", color = style.on_variant }),
      Row { height = 44, padding = { 0, 12, 0, 12 }, radius = style.round(12), align = "center",
            background = style.container_high,
            Input { id = "notes:" .. t.uid, grow = 1, value = t.notes or "", placeholder = "Add a note",
                    font = style.font, size = 14, color = style.on_surface, placeholder_color = style.on_variant,
                    cursor_color = style.primary,
                    on_submit = function(text) calendar.save { uid = t.uid, notes = text ~= "" and text or false } end } } },
    Column { gap = 6, align = "start",
      ui.text("List", { size = 12, weight = "semibold", color = style.on_variant }),
      Column { gap = 6, align = "start", moves } },
    Box { grow = 1 },
    Row { gap = 8,
      ui.button { t.done and "Not done" or "Done", kind = "tonal", icon = t.done and "undo" or "check",
                  id = "pane:done", on_click = function() calendar.done(t.uid, not t.done) end },
      ui.button { "Delete", kind = "danger", icon = "delete", id = "pane:delete", on_click = function() delete(t.uid) end } },
  }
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
  local open, done = tasks_of(list.id, false), tasks_of(list.id, true)
  local width = (screen.width or 880) - 240 - 24 - (find(selected.value) and 312 or 0) - 8
  local rows = {}
  for i, t in ipairs(open) do rows[#rows + 1] = task_row(t, i, width) end
  if #open == 0 then
    rows[1] = Box { height = 160, width = width, justify = "center", align = "center",
      ui.empty { icon = "done_all", title = #done > 0 and "All done" or "Nothing here",
                 text = #done > 0 and "Everything on this list is done" or "Add a task above" } }
  end
  if #done > 0 then
    local unfolded = done_open.value == "yes"
    rows[#rows + 1] = Row { id = "done:header", height = 44, width = width, align = "center", gap = 8,
      padding = { 0, 8, 0, 8 }, cursor = "pointer",
      on_click = function() done_open.value = unfolded and "no" or "yes" end,
      Icon { unfolded and "expand_more" or "chevron_right", size = 20, color = style.on_variant },
      ui.text("Done · " .. #done, { size = 13, weight = "semibold", color = style.on_variant, grow = 1 }),
      ui.button { clearing.value and "Clear them all?" or "Clear", kind = clearing.value and "danger" or "text",
                  id = "done:clear", size = "small", on_click = clear_done } }
    if unfolded then
      for i, t in ipairs(done) do rows[#rows + 1] = task_row(t, #open + i, width) end
    end
  end
  return Column { grow = 1, self = "stretch", gap = 8, align = "stretch",
    Row { height = 76, align = "center", padding = { 0, 8, 0, 8 },
      Column { grow = 1, gap = 0,
        ui.text(list.name, { size = 30 }),
        ui.text(#open == 0 and "Nothing left" or (#open .. " left"), { size = 13, color = style.on_variant }) } },
    Row { id = "add", height = 52, radius = 26, padding = { 0, 18, 0, 16 }, gap = 12, align = "center",
          background = style.container_high, cursor = "text",
      Icon { "add", size = 22, color = style.primary },
      Input { id = "add:input", grow = 1, value = draft.value, placeholder = "Add a task", font = style.font, size = 15,
              color = style.on_surface, placeholder_color = style.on_variant, cursor_color = style.primary,
              on_change = function(text) draft.value = text end, on_submit = add } },
    Scroll { id = "tasks", grow = 1, gap = GAP, rows },
  }
end

return Window {
  title = "Tasks",
  app_id = "callia.todo",
  size = { 980, 640 },
  min_size = { 640, 440 },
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
