-- The side sheet beside the bar while it's being arranged (bar.lua's edit
-- mode): the bar's style and edge, the modules not in it to add, and the
-- picked module's own options. It opens and closes with edit mode, on the
-- side away from the bar. Everything it sets goes to callia.conf's [bar].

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
    return { ui.text("Click a module on the bar for its options; drag it to move it, onto another to share a capsule, or off the bar to take it out.",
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
    background = style.container_low, shadow = style.shadow_high,
    radius = right and { style.round(28), 0, 0, style.round(28) } or { 0, style.round(28), style.round(28), 0 },
    enter = { translate_x = right and 340 or -340 }, exit = { translate_x = right and 340 or -340 },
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
    #missing > 0 and heading("Add") or false,
    #missing > 0 and adds or false,
  }
  for _, w in ipairs(picked_part()) do body[#body + 1] = w end
  return Column(body)
end

return Layer {
  layer = "overlay",
  anchor = edge,
  namespace = "callia-barsheet",
  width = 340 + 8,
  exclusive = 0,
  keyboard = "on_demand",
  visible = function() return open.value end,
  on_key = ui.keys { Escape = done },
  function() return sheet() end,
}
