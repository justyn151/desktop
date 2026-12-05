-- Settings: the shared look and the animations, written to caliv.conf as
-- you change them, so the shell and every app redraw with it. Run it with
-- `caliv app settings`, or from the launcher.
--
-- caliv.conf keeps its comments and everything this window doesn't show;
-- a value set back to the default stays in the file.

local ui = require "ui"

local conf_path = caliv.directory .. "/caliv.conf"

local icons = {
  -- Material Design icons from the Nerd Font (nf-md-*).
  glass = "\u{f00b5}", tint = "\u{f0266}", opacity = "\u{f05cc}", corners = "\u{f0607}",
  motion = "\u{f093a}", speed = "\u{f04c5}", wallpaper = "\u{f0e09}", file = "\u{f107b}",
}

-- caliv.conf as lines, and a value set in a section: the key's line
-- replaced, or added at the end of the section (made when missing).
local function read_lines()
  local lines = {}
  local file = io.open(conf_path, "r")
  if file then
    for line in file:lines() do lines[#lines + 1] = line end
    file:close()
  end
  return lines
end

local function read_value(section, key)
  local current
  for _, line in ipairs(read_lines()) do
    local name = line:match("^%s*%[([^%]]+)%]%s*$")
    if name then current = name
    elseif current == section then
      local k, v = line:match("^%s*([%w_]+)%s*=%s*(.-)%s*$")
      if k == key then return v end
    end
  end
  return nil
end

local function write_value(section, key, value)
  local lines = read_lines()
  local current, section_end, done = nil, nil, false
  for i, line in ipairs(lines) do
    local name = line:match("^%s*%[([^%]]+)%]%s*$")
    if name then
      current = name
    elseif current == section then
      local k = line:match("^%s*([%w_]+)%s*=")
      if k == key then
        lines[i] = key .. " = " .. value
        done = true
        break
      end
      if line:match("%S") then section_end = i end
    end
    if name == section then section_end = i end
  end
  if not done then
    if section_end then
      table.insert(lines, section_end + 1, key .. " = " .. value)
    else
      if #lines > 0 and lines[#lines]:match("%S") then lines[#lines + 1] = "" end
      lines[#lines + 1] = "[" .. section .. "]"
      lines[#lines + 1] = key .. " = " .. value
    end
  end
  -- Written whole and renamed into place, so caliv never reads half a file.
  local temp = conf_path .. ".new"
  local file = io.open(temp, "w")
  if not file then return false end
  file:write(table.concat(lines, "\n"), "\n")
  file:close()
  return os.rename(temp, conf_path)
end

-- A slider writes once it's been still a moment, not at every step.
local pending = {}
local function write_later(section, key, value)
  local id = section .. "." .. key
  if pending[id] then pending[id]:stop() end
  pending[id] = caliv.after(0.25, function()
    pending[id] = nil
    write_value(section, key, value)
  end)
end

-- What a slider shows while it's dragged, ahead of caliv.conf.
local dragging = { tint = state(nil), opacity = state(nil), roundness = state(nil) }

local function number(value, fallback)
  return tonumber(value) or fallback
end

-- 0.50 as "0.5", 1.00 as "1".
local function format(value)
  local text = string.format("%.2f", value):gsub("0+$", ""):gsub("%.$", "")
  return text
end

local function slider_row(t)
  local live = dragging[t.key]
  return function()
    local value = live.value or t.value()
    return ui.row {
      id = t.key, title = t.title, leading = t.icon,
      subtitle = t.describe(value),
      trailing = ui.slider {
        id = t.key .. ":slider", width = 220, step = t.step or 0.01,
        value = (value - t.low) / (t.high - t.low),
        on_change = function(fraction)
          local v = t.low + fraction * (t.high - t.low)
          live.value = v
          write_later("style", t.key, format(v))
        end,
      },
    }
  end
end

local function percent(value) return math.floor(value * 100 + 0.5) .. "%" end

local look = ui.section { "Look",
  function()
    return ui.row {
      id = "glass", title = "Frosted glass", leading = icons.glass,
      subtitle = "The bar shows the wallpaper behind it, blurred",
      trailing = ui.switch { id = "glass:switch", on = theme.glass,
                             on_change = function(on) write_value("style", "glass", tostring(on)) end },
    }
  end,
  slider_row { key = "tint", title = "Glass tint", icon = icons.tint, low = 0, high = 1,
               value = function() return theme.tint end,
               describe = function(v)
                 if not theme.glass then return percent(v) .. ", used when frosted glass is on" end
                 return percent(v) .. (v < 0.2 and ", very clear" or v > 0.7 and ", nearly solid" or "")
               end },
  slider_row { key = "opacity", title = "Panel opacity", icon = icons.opacity, low = 0.5, high = 1,
               value = function() return theme.opacity end,
               describe = function(v) return percent(v) .. " for panels, cards, the launcher and the OSD" end },
  slider_row { key = "roundness", title = "Corners", icon = icons.corners, low = 0, high = 2, step = 0.05,
               value = function() return theme.roundness end,
               describe = function(v) return v < 0.05 and "Square" or v < 0.75 and "Slightly rounded"
                 or v < 1.25 and "Rounded (the default)" or "Extra round" end },
}

local speeds = { { "0.5", "Slow" }, { "1", "Normal" }, { "1.5", "Fast" }, { "2", "Faster" } }

local motion = ui.section { "Motion",
  function()
    local enabled = read_value("animation", "enabled") ~= "false"
    return ui.row {
      id = "animations", title = "Animations", leading = icons.motion,
      subtitle = enabled and "Things slide, grow and fade" or "Everything jumps straight to its place",
      trailing = ui.switch { id = "animations:switch", on = enabled,
                             on_change = function(on) write_value("animation", "enabled", tostring(on)) end },
    }
  end,
  function()
    local speed = format(number(read_value("animation", "speed"), 1))
    return ui.row {
      id = "speed", title = "Speed", leading = icons.speed,
      trailing = ui.segmented { id = "speed:choice", value = speed, options = speeds,
                                on_change = function(v) write_value("animation", "speed", v) end },
    }
  end,
}

local desktop = ui.section { "Desktop",
  ui.row {
    id = "wallpaper", title = "Wallpaper", leading = icons.wallpaper,
    subtitle = "Pick one, and the colours follow it (Super+W)",
    trailing = ui.button { "Choose", icon = icons.wallpaper,
                           on_click = function() exec.run("caliv msg wallpapers show") end },
  },
  ui.row {
    id = "file", title = "caliv.conf", leading = icons.file,
    subtitle = "Everything here, and the fonts, as a file",
    trailing = ui.button { "Open", kind = "text",
                           on_click = function() exec.run("xdg-open '" .. conf_path:gsub("'", "'\\''") .. "'") end },
  },
}

-- caliv.conf saved (here or anywhere): this window runs again with it, so
-- what the sliders held while dragged is the file's now.
for _, live in pairs(dragging) do live.value = nil end

return Window {
  title = "Settings",
  app_id = "caliv.settings",
  size = { 720, 640 },
  min_size = { 520, 420 },

  Column {
    self = "stretch", background = style.window, align = "stretch",
    Row {
      padding = { 22, 28, 14, 28 }, gap = 12,
      ui.text("Settings", { size = 26, weight = "bold" }),
      Spacer {},
      ui.text("caliv " .. caliv.version, { size = 12, color = style.on_variant }),
    },
    Scroll {
      id = "page", grow = 1,
      Column { padding = { 4, 24, 24, 24 }, gap = 22, align = "stretch", look, motion, desktop },
    },
  },
}
