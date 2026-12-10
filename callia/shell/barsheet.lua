-- The sheet beside the bar while it's being arranged (bar.lua's edit
-- mode): the bar's style and edge, what's on the bar in its three sections
-- (each module moved along or taken out), the modules not on it to add,
-- and the picked module's own options. It opens and closes with edit mode,
-- a card on the side away from the bar and clear of it, so all of the bar
-- stays in reach. Its Done is the only one. The keys: Left and Right (or Up
-- and Down) move the picked module, Delete takes it out, Escape is Done.
-- Everything it sets goes to callia.conf's [bar].

local conf = require "conf"
local ui = require "ui"
local barlayout = require "barlayout"
local look = barlayout.look()
local sections = barlayout.sections()

local open = callia.keep("open", false)
local picked = callia.keep("picked", "")

callia.on_message(function(what, arg)
  if what == "show" then open.value = true picked.value = arg or ""
  elseif what == "hide" then open.value = false
  elseif what == "pick" then picked.value = arg or ""
  end
end)

local function done() callia.send("bar", "done") end
local function pick(name)
  picked.value = name
  callia.send("bar", "pick", name)
end
local function set(key, value) conf.set(conf.path, "bar", key, tostring(value)) end
local function save(new_sections) conf.set(conf.path, "bar", barlayout.lines(new_sections)) end

local function bar_edge() return compositor.mode() == "floating" and look.edge or "top" end
local function edge() return bar_edge() == "right" and "left" or "right" end

local function heading(text)
  return ui.text(text, { size = 13, weight = "semibold", color = style.primary })
end

-- A setting as a row: its title, and the control at its end.
local function row(title, control, subtitle)
  return Row { self = "stretch", gap = 12, align = "center", padding = { 6, 0 },
    Column { grow = 1, gap = 2, align = "start",
      ui.text(title, { size = 14, weight = "medium", wrap = true }),
      subtitle and ui.text(subtitle, { size = 12, color = style.on_variant, wrap = true }) or false },
    control }
end

local function switch(key, default, title, subtitle)
  local on = conf.get("bar", key, default)
  return row(title, ui.switch { id = "sheet:" .. key, on = on, on_change = function(v) set(key, v) end }, subtitle)
end

local function choice(key, value, options, title)
  return row(title, ui.segmented { id = "sheet:" .. key, value = tostring(value), options = options,
                                   on_change = function(v) set(key, v) end })
end

-- Each module's own options.
local options = {
  clock = function()
    return {
      choice("hours", conf.get("bar", "hours", 24), { { "24", "24-hour" }, { "12", "12-hour" } }, "Hours"),
      switch("seconds", false, "Seconds"),
      switch("date", false, "Date", "Always beside the time"),
    }
  end,
  battery = function() return { switch("battery_percent", true, "Percentage", "Not on a side") } end,
  volume = function() return { switch("volume_percent", true, "Percentage", "Not on a side") } end,
  workspaces = function()
    return {
      switch("workspace_numbers", false, "Numbers", "Each workspace's number in its dot"),
      row("Shown", ui.stepper { id = "sheet:workspaces_shown", value = conf.get("bar", "workspaces_shown", 5),
                                 min = 1, max = 10, on_change = function(v) set("workspaces_shown", v) end },
          "At least this many"),
    }
  end,
  media = function()
    return { choice("media", conf.get("bar", "media", "island"),
                    { { "island", "Island" }, { "bar", "Bar" }, { "off", "Off" } }, "What's playing") }
  end,
}

local function picked_part()
  local name = picked.value
  local module = name ~= "" and barlayout.module(name)
  if not module then
    return { ui.text("Click a module, here or on the bar, for its options. On the bar, drag it to move it, onto another to share a capsule; its × takes it out. The arrow keys move the picked one, Delete takes it out.",
                     { size = 13, color = style.on_variant, wrap = true, max_width = 296 }) }
  end
  local list = { Row { gap = 10, align = "center",
    Icon { module[3], size = 20, color = style.on_surface }, heading(module[2]) } }
  for _, w in ipairs(options[name] and options[name]() or {}) do list[#list + 1] = w end
  local where, i = barlayout.find(sections, name)
  local buttons = Row { gap = 8, padding = { 6, 0 } }
  if where and #sections[where][i] > 1 then
    buttons[#buttons + 1] = ui.button { "Own capsule", id = "sheet:split", icon = "link_off", size = "small",
      on_click = function() save(barlayout.place(sections, name, where, i + 1)) end }
  end
  buttons[#buttons + 1] = ui.button { "Take out", id = "sheet:remove", icon = "delete", size = "small",
    on_click = function()
      save(barlayout.remove(sections, name))
      picked.value = ""
    end }
  list[#list + 1] = buttons
  return list
end

-- What's on the bar: each section's capsules, a module a row, with a
-- button to move its capsule along and one to take the module out.
local section_titles = { start = "Start", centre = "Centre", ["end"] = "End" }
local function placed()
  local list = { gap = 2, align = "stretch" }
  for _, name in ipairs(barlayout.section_names) do
    list[#list + 1] = ui.text(section_titles[name], { size = 12, weight = "semibold", color = style.on_variant })
    if #sections[name] == 0 then
      list[#list + 1] = ui.text("Nothing", { size = 13, color = style.on_variant })
    end
    for i, capsule in ipairs(sections[name]) do
      for j, m in ipairs(capsule) do
        local module = barlayout.module(m)
        local chosen = picked.value == m
        list[#list + 1] = Row {
          id = "placed:" .. m, height = 40, gap = 6, align = "center", padding = { 0, 4, 0, 10 },
          radius = style.round(12), cursor = "pointer",
          background = chosen and style.secondary_container or style.clear,
          hovered = { background = style.hover(chosen and style.secondary_container or style.container_low,
                                               style.on_surface) },
          animate = { background = style.soft },
          on_click = function() pick(chosen and "" or m) end,
          -- A capsule shared: the line along its modules.
          #capsule > 1 and Box { width = 3, height = j == 1 and 20 or 40, translate_y = j == 1 and 10 or (j == #capsule and -10 or 0),
                                 radius = 2, background = style.primary } or Box { width = 3 },
          Icon { module and module[3] or "widgets", size = 18,
                 color = chosen and style.on_secondary_container or style.on_variant },
          ui.text(module and module[2] or m, { size = 14, grow = 1, max_lines = 1,
                  color = chosen and style.on_secondary_container or style.on_surface }),
          j == 1 and ui.icon_button { "chevron_left", id = "placed:" .. m .. ":back", size = 32,
                                      on_click = function() save(barlayout.move(sections, name, i, -1)) end } or nil,
          j == 1 and ui.icon_button { "chevron_right", id = "placed:" .. m .. ":on", size = 32,
                                      on_click = function() save(barlayout.move(sections, name, i, 1)) end } or nil,
          ui.icon_button { "close", id = "placed:" .. m .. ":remove", size = 32,
                           on_click = function()
                             if chosen then pick("") end
                             save(barlayout.remove(sections, m))
                           end },
        }
      end
    end
  end
  return Column(list)
end

-- The picked module moved one place along (by -1 or 1), or taken out.
local function move_picked(by)
  local name, i = barlayout.find(sections, picked.value)
  if name then save(barlayout.move(sections, name, i, by)) end
end
local function remove_picked()
  if picked.value == "" then return end
  local name = picked.value
  pick("")
  save(barlayout.remove(sections, name))
end

local function sheet()
  local missing = barlayout.missing(sections)
  local adds = Column { gap = 6, align = "start" }
  for _, m in ipairs(missing) do
    adds[#adds + 1] = ui.button { m[2], id = "sheet:add:" .. m[1], icon = m[3], size = "small",
                                  on_click = function() save(barlayout.place(sections, m[1], "end")) end }
  end
  local right = edge() == "right"
  local body = {
    id = "sheet", width = 340, self = "stretch", gap = 14, padding = { 16, 20, 20, 24 }, align = "stretch",
    background = style.container_low, shadow = style.shadow_high, radius = style.round(28),
    enter = { translate_x = right and 360 or -360 }, exit = { translate_x = right and 360 or -360 },
    animate = { translate_x = style.motion.default_spatial },
    Row { gap = 8, align = "center", height = 48,
      ui.text("Arrange the bar", { size = 22, grow = 1 }),
      ui.button { "Done", id = "sheet:done", kind = "filled", icon = "check", on_click = done } },
    heading("Style"),
    ui.segmented { id = "sheet:style", value = look.style, on_change = function(v) set("style", v) end,
                   options = { { "floating", "Floating" }, { "island", "Island" }, { "latch", "Latch" } } },
    heading("Edge"),
    ui.segmented { id = "sheet:edge", value = look.edge, on_change = function(v) set("edge", v) end,
                   options = { { "top", "Top" }, { "bottom", "Bottom" }, { "left", "Left" }, { "right", "Right" } } },
    heading("On the bar"),
    placed(),
    #missing > 0 and heading("Add") or false,
    #missing > 0 and adds or false,
  }
  for _, w in ipairs(picked_part()) do body[#body + 1] = w end
  -- Taller than the screen leaves it: the body scrolls under its title.
  local title = table.remove(body, 1)
  local rest = { gap = 14, align = "stretch" }
  for i = 1, #body do if body[i] then rest[#rest + 1] = body[i] end end
  local card = {}
  for k, v in pairs(body) do if type(k) ~= "number" then card[k] = v end end
  card[1] = title
  card[2] = Scroll { id = "sheet:scroll", grow = 1, fade = style.edge_fade, Column(rest) }
  return Column(card)
end

-- Clear of the bar, whichever edge it's on (and of nothing else's zones,
-- so it's placed the same under any compositor): past it along the top or
-- bottom, or on the far side from a side bar.
local function reserved() return look.style == "latch" and look.thickness or look.thickness + look.gap + 2 end
local function margins()
  local at, m = bar_edge(), 8
  if at == "top" then return { reserved() + m, m, m, m } end
  if at == "bottom" then return { m, m, reserved() + m, m } end
  return { m, m, m, m }
end

return Layer {
  layer = "overlay",
  anchor = function() return { edge(), "top", "bottom" } end,
  margin = margins,
  namespace = "callia-barsheet",
  width = 340,
  exclusive = -1,
  keyboard = "on_demand",
  visible = function() return open.value end,
  on_key = ui.keys {
    Escape = done,
    Left = function() move_picked(-1) end, Up = function() move_picked(-1) end,
    Right = function() move_picked(1) end, Down = function() move_picked(1) end,
    Delete = remove_picked, BackSpace = remove_picked,
  },
  function() return sheet() end,
}
