-- Quick add: a field for a task from anywhere, on a shortcut (`callia msg
-- todo add`, or `callia msg todo add LIST`). Typed in plain words, as in
-- todo: "buy milk tomorrow 17:00 #home !!"; what it took shows under the
-- field as you type. Return adds it to the chosen list and closes; Tab goes
-- to the next list; Escape or a click outside closes. It writes through the
-- calendar service, so todo and cal show it at once.

local ui = require "ui"

local open = state(false)
local text = state("")
local list = state(nil) -- A collection's id; nil for the first.
local modal = ui.motion("modal", { rise = -10 })

local function lists()
  local only, both = {}, {}
  for _, c in ipairs(calendar.collections) do
    if c.tasks then table.insert(c.events and both or only, c) end
  end
  for _, c in ipairs(both) do only[#only + 1] = c end
  return only
end

local function chosen()
  local all = lists()
  for _, c in ipairs(all) do if c.id == list.value then return c end end
  return all[1]
end

local function close() open.value = false end

callia.on_message(function(what, name)
  if what == "add" or what == "show" or what == "toggle" then
    if what == "toggle" and open.value then close() return end
    text.value = ""
    list.value = nil
    if name then
      for _, c in ipairs(lists()) do
        if c.id == name or (c.name or ""):lower() == name:lower() then list.value = c.id end
      end
    end
    open.value = true
    callia.focus("quick:input")
  elseif what == "hide" then
    close()
  end
end)

local function trim(s) return (s:gsub("^%s+", ""):gsub("%s+$", "")) end

local function add()
  local typed = trim(text.value)
  local c = chosen()
  if typed == "" or not c then return end
  local p = calendar.parse(typed)
  local last = 0
  for _, t in ipairs(calendar.tasks { collection = c.id, done = false }) do last = math.max(last, t.order or 0) end
  calendar.save { kind = "task", collection = c.id, summary = p.title ~= "" and p.title or typed,
                  due = p.due or false, all_day = p.all_day or false, priority = p.priority or false,
                  categories = p.tags, rrule = p.rrule or false, order = last + 1 }
  callia.send("snackbar", "show", "todo", tostring(os.time()), "Added to " .. (c.name or c.id), "task_alt")
  close()
end

local function next_list(by)
  local all = lists()
  if #all == 0 then return end
  local at = 1
  local c = chosen()
  for k, other in ipairs(all) do if c and other.id == c.id then at = k end end
  list.value = all[(at - 1 + by) % #all + 1].id
end

local function when_text(due, all_day)
  local function midnight(t)
    local d = os.date("*t", t)
    return os.time { year = d.year, month = d.month, day = d.day, hour = 0 }
  end
  local today, day = midnight(os.time()), midnight(due)
  local words
  if day == today then words = "Today"
  elseif day == midnight(today + 36 * 3600) then words = "Tomorrow"
  elseif day > today and day < today + 7 * 86400 then words = os.date("%A", day)
  else words = tostring(tonumber(os.date("%d", day))) .. os.date(" %b", day) end
  if not all_day then words = words .. " " .. os.date("%H:%M", due) end
  return words
end

local function chip(icon, label, tone)
  return Row { gap = 4, align = "center", padding = { 0, 10 }, height = 26, radius = style.round(13),
    background = callia.alpha(tone, 0.16),
    icon and Icon { icon, size = 14, color = tone } or false,
    ui.text(label, { size = 12, color = tone, weight = "medium" }) }
end

local function preview()
  local typed = trim(text.value)
  if typed == "" then
    return ui.text("Type a task: buy milk tomorrow 17:00 #home !!  ·  every mon  ·  in 2 hours",
                   { size = 12, color = style.on_variant, padding = { 0, 8 } })
  end
  local p = calendar.parse(typed)
  local row = { gap = 8, align = "center", padding = { 0, 4 } }
  if p.due then row[#row + 1] = chip(p.all_day and "event" or "schedule", when_text(p.due, p.all_day), style.primary) end
  if p.rrule then row[#row + 1] = chip("repeat", "Repeats", style.primary) end
  if p.priority then
    local high, mid = p.priority <= 4, p.priority == 5
    row[#row + 1] = chip("flag", high and "High" or mid and "Medium" or "Low",
                         high and style.danger or mid and style.tertiary or style.on_variant)
  end
  for _, tag in ipairs(p.tags) do row[#row + 1] = chip(nil, "#" .. tag, style.primary) end
  row[#row + 1] = ui.text(p.title ~= "" and ("“" .. p.title .. "”") or "", { size = 12, color = style.on_variant, max_lines = 1 })
  return Row(row)
end

local function list_chips()
  local all = lists()
  if #all == 0 then
    return ui.text("No task lists yet: make one in Tasks", { size = 12, color = style.danger, padding = { 0, 8 } })
  end
  local c = chosen()
  local row = { gap = 6, align = "center", padding = { 0, 4 } }
  for _, other in ipairs(all) do
    row[#row + 1] = ui.chip { other.name or other.id, id = "quick:list:" .. other.id, kind = "filter",
                              selected = c and other.id == c.id,
                              on_click = function() list.value = other.id callia.focus("quick:input") end }
  end
  return Row(row)
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = -1,
  output = "focused",
  keyboard = "exclusive",
  namespace = "callia-todo",
  visible = function() return open.value end,
  on_key = ui.keys {
    Escape = close,
    Tab = function() next_list(1) end,
    ["shift+Tab"] = function() next_list(-1) end,
  },

  ui.scrim(),

  Column {
    self = "stretch", align = "center", padding = { 160, 0, 0, 0 },
    on_click = close, cursor = "default",
    Column {
      id = "card", on_click = function() end, cursor = "default",
      width = 620, padding = 12, gap = 10, radius = style.round(28),
      background = style.panel, shadow = style.shadow_high,
      clip = true, origin_y = 0,
      enter = modal.enter, exit = modal.exit, animate = modal.animate,
      Row { height = 56, radius = style.round(28), padding = { 0, 20, 0, 18 }, gap = 12, align = "center",
            background = style.container_high,
        Icon { "add_task", size = 22, color = style.primary },
        function()
          return Input { id = "quick:input", grow = 1, value = text.value, focus = true,
                         placeholder = "Add a task", font = style.font, size = 17,
                         color = style.on_surface, placeholder_color = style.on_variant, cursor_color = style.primary,
                         on_change = function(t) text.value = t end, on_submit = add }
        end },
      preview,
      list_chips,
    },
  },
}
