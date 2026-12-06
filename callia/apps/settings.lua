-- Settings: the desktop's options in one window, each written to its own
-- file as you change it, so what reads that file follows at once:
--
--   Appearance, Bar, Notifications   callia.conf (beside the components)
--   Wallpaper                        wall.conf and the wallpaper itself
--   Windows                          dwl.conf (dwl reads it again on save)
--   Screenshots                      shot.conf
--   Devices                          the panels for sound, Bluetooth and Wi-Fi
--
-- Run it with `callia app settings`, or from the launcher. The files keep
-- their comments and everything this window doesn't show.

local ui = require "ui"
local conf = require "conf"

local home = os.getenv("HOME") or ""
local function xdg(variable, fallback)
  local value = os.getenv(variable)
  if value and value:sub(1, 1) == "/" then return value end
  return home .. "/" .. fallback
end
local config_home = xdg("XDG_CONFIG_HOME", ".config")
local state_home = xdg("XDG_STATE_HOME", ".local/state")

local paths = {
  callia = conf.path,
  dwl = config_home .. "/dwl/dwl.conf",
  wall = config_home .. "/wall/wall.conf",
  shot = config_home .. "/shot/shot.conf",
  dnd = state_home .. "/callia/notifications",       -- Do not disturb, as callia keeps it.
  selection = state_home .. "/wall/selection",      -- The wallpaper and its mode, as wall keeps them.
}

-- Each file as a state: a binding that reads one builds again when it changes.
local watched = {}
for name, path in pairs(paths) do watched[name] = files.read(path) end

local function get(file, section, key, default)
  return conf.value(conf.parse(watched[file].value), section, key, default)
end
local function set(file, section, key, value)
  conf.set(paths[file], section, key, value)
end

local function quote(text) return "'" .. tostring(text):gsub("'", "'\\''") .. "'" end

local icons = {
  -- Material Design icons from the Nerd Font (nf-md-*).
  pick = "\u{f0140}", search = "\u{f0349}",
  appearance = "\u{f03d8}", bar = "\u{f06fc}", notifications = "\u{f009c}", wallpaper = "\u{f0e09}",
  windows = "\u{f05b2}", screenshots = "\u{f0e51}", devices = "\u{f0121}", about = "\u{f02fd}",
  glass = "\u{f00b5}", blur = "\u{f00b8}", tint = "\u{f0266}", opacity = "\u{f05cc}", corners = "\u{f0607}",
  font = "\u{f06d6}", mono = "\u{f0169}", motion = "\u{f093a}", speed = "\u{f04c5}",
  shape = "\u{f0570}", numbers = "\u{f03a0}", height = "\u{f084e}", clock = "\u{f0150}", seconds = "\u{f0e97}",
  dnd = "\u{f00a0}", timer = "\u{f051b}", stack = "\u{f09fe}", history = "\u{f02da}",
  image = "\u{f02e9}", fit = "\u{f0a24}", colour = "\u{f0266}", folder = "\u{f0770}", subfolders = "\u{f107f}",
  gaps = "\u{f00c7}", inner = "\u{f0bcc}", outer = "\u{f00ce}", smart = "\u{f05af}",
  border = "\u{f00d0}", palette = "\u{f03d8}",
  clipboard = "\u{f014c}", bell = "\u{f009e}", open = "\u{f02e9}", pointer = "\u{f01c0}",
  sound = "\u{f057e}", bluetooth = "\u{f00af}", wifi = "\u{f05a9}", chevron = "\u{f0142}",
  file = "\u{f107b}",
}

-- Writes from a slider wait until it's been still a moment.
local pending = {}
local function later(id, f)
  if pending[id] then pending[id]:stop() end
  pending[id] = callia.after(0.25, function() pending[id] = nil f() end)
end

-- 0.50 as "0.5", 1.00 as "1".
local function format(value)
  local text = string.format("%.2f", value):gsub("0+$", ""):gsub("%.$", "")
  return text
end
local function percent(value) return math.floor(value * 100 + 0.5) .. "%" end

-- A row with a switch: on() reads it, set(on) writes it.
local function switch_row(t)
  return function()
    local on = t.on()
    return ui.row {
      id = t.id, title = t.title, leading = t.icon,
      subtitle = type(t.subtitle) == "function" and t.subtitle(on) or t.subtitle,
      trailing = ui.switch { id = t.id .. ":switch", on = on, on_change = t.set },
    }
  end
end

-- A row with a slider from low to high: value() reads it, set(v) writes it
-- once the slider rests. What it shows while dragged runs ahead of the file,
-- until the file changes.
local function slider_row(t)
  local live = state(nil)
  callia.on_change(function() return watched[t.file].value or "" end, function() live.value = nil end)
  return function()
    local value = live.value or t.value()
    local span = t.high - t.low
    return ui.row {
      id = t.id, title = t.title, leading = t.icon,
      subtitle = t.describe(value),
      trailing = ui.slider {
        id = t.id .. ":slider", width = 220, step = (t.step or 0.01) / span,
        value = (value - t.low) / span,
        on_change = function(fraction)
          local v = t.low + fraction * span
          live.value = v
          later(t.id, function() t.set(v) end)
        end,
      },
    }
  end
end

-- A row with choices: options { { value, "Label" } }, compared as strings.
local function choice_row(t)
  return function()
    return ui.row {
      id = t.id, title = t.title, leading = t.icon,
      subtitle = type(t.subtitle) == "function" and t.subtitle() or t.subtitle,
      trailing = ui.segmented { id = t.id .. ":choice", value = tostring(t.value()), options = t.options,
                                on_change = t.set },
    }
  end
end

-- A row with a text field, written on Enter.
local function field_row(t)
  return function()
    return ui.row {
      id = t.id, title = t.title, leading = t.icon, subtitle = t.subtitle,
      trailing = Row {
        gap = 6,
        ui.field { id = t.id .. ":field", width = t.width or 260, value = t.value(),
                   placeholder = t.placeholder, on_submit = t.set },
        t.extra,
      },
    }
  end
end

-- A row that opens something.
local function link_row(t)
  return ui.row {
    id = t.id, title = t.title, leading = t.icon, subtitle = t.subtitle, on_click = t.on_click,
    trailing = Icon { icons.chevron, size = 18, color = style.on_variant },
  }
end

-- Appearance: callia.conf's [style], [font] and [animation].

local function style_slider(t)
  t.file = "callia"
  t.value = function() return theme[t.id] end
  t.set = function(v) set("callia", "style", t.id, format(v)) end
  return slider_row(t)
end

-- The font picker: a Popup by the font's field, the installed families in
-- a Scroll of items, each name with a sample in its own font. Choosing one
-- puts it first and keeps the fallbacks after it.
local picking = state(nil) -- "sans" or "mono" while its picker is open.
local font_search = state("")

local function choose_font(key, name)
  local now = get("callia", "font", key, "")
  local rest = now:match("^[^,]*,(.*)$")
  set("callia", "font", key, rest and (name .. "," .. rest) or name)
  picking.value = nil
end

local function font_choice(name)
  local key = picking.value
  local using = key == "mono" and theme.font or theme.sans
  local first = (using:match("^%s*([^,:]*)") or ""):lower()
  local chosen = first == name:lower()
  return Row {
    height = 34, padding = { 0, 12 }, gap = 10, radius = style.round(10), cursor = "pointer",
    background = chosen and callia.alpha(style.primary, 0.14) or style.clear,
    hovered = { background = callia.alpha(style.on_surface, 0.08) },
    animate = { background = style.soft },
    on_click = function() choose_font(key, name) end,
    ui.text(name, { size = 13, grow = 1, weight = chosen and "semibold" or nil }),
    Text { "Aa", font = name, size = 15, color = style.on_variant },
  }
end

local function font_name(name) return name end

local function font_matches(kind)
  local words = font_search.value:lower()
  local list = fonts.families(kind == "mono" and "mono" or nil)
  if words == "" then return list end
  local found = {}
  for _, name in ipairs(list) do
    if name:lower():find(words, 1, true) then found[#found + 1] = name end
  end
  return found
end

local function font_picker(key)
  return Box {
    function()
      return ui.icon_button { icons.pick, id = key .. ":pick", selected = picking.value == key,
                              on_click = function()
                                font_search.value = ""
                                picking.value = picking.value ~= key and key or nil
                              end }
    end,
    function()
      if picking.value ~= key then return nil end
      return Popup {
        id = "font-picker:" .. key, place = "below",
        on_close = function() picking.value = nil end,
        width = 320, padding = 8, gap = 6, radius = style.round(18), align = "stretch",
        background = style.container_high, border = 1, border_color = style.outline,
        origin_y = 0,
        enter = { opacity = 0, scale = 0.96, translate_y = -4 },
        exit = { opacity = 0 },
        animate = { opacity = ease { duration = 0.12 }, scale = style.quick, translate_y = style.quick },
        ui.field { id = "font-search", width = 304, placeholder = "Search fonts", focus = true,
                   value = font_search.value,
                   on_change = function(text) font_search.value = text end },
        function()
          local list = font_matches(key)
          if #list == 0 then
            return Row { height = 60, padding = { 0, 12 },
                         ui.text("No font is called that", { size = 13, color = style.on_variant }) }
          end
          -- A new search starts at the top: its own Scroll.
          -- It opens at the font in use.
          local using = key == "mono" and theme.font or theme.sans -- With the default when unset.
          local first = (using:match("^%s*([^,:]*)") or ""):lower()
          local at
          for i, name in ipairs(list) do if name:lower() == first then at = i break end end
          return Scroll { id = "fonts:" .. font_search.value, height = math.min(340, #list * 36), gap = 2, items = list,
                          row = font_choice, key = font_name, row_height = 34, start = at }
        end,
      }
    end,
  }
end

local function font_row(t)
  return field_row {
    extra = font_picker(t.key),
    id = t.key .. "-font", title = t.title, icon = t.icon, width = 240,
    subtitle = t.subtitle,
    value = function() return get("callia", "font", t.key, "") end,
    placeholder = t.default,
    set = function(text)
      text = text:gsub("^%s+", ""):gsub("%s+$", "")
      if text == "" then text = t.default end
      if text:find(":", 1, true) then return end -- Not a family: fontconfig's own options.
      set("callia", "font", t.key, text)
    end,
  }
end

local function appearance()
  return {
    ui.section { "Look",
      switch_row { id = "glass", title = "Frosted glass", icon = icons.glass,
                   subtitle = "The bar shows the wallpaper behind it, blurred",
                   on = function() return theme.glass end,
                   set = function(on) set("callia", "style", "glass", tostring(on)) end },
      style_slider { id = "tint", title = "Glass tint", icon = icons.tint, low = 0, high = 1,
                     describe = function(v)
                       if not theme.glass then return percent(v) .. ", used when frosted glass is on" end
                       return percent(v) .. (v < 0.2 and ", very clear" or v > 0.7 and ", nearly solid" or "")
                     end },
      style_slider { id = "blur", title = "Glass blur", icon = icons.blur, low = 0, high = 1,
                     describe = function(v)
                       if not theme.glass then return percent(v) .. ", used when frosted glass is on" end
                       return percent(v) .. (v < 0.1 and ", nearly sharp" or v > 0.75 and ", only colour shows" or "")
                     end },
      style_slider { id = "opacity", title = "Panel opacity", icon = icons.opacity, low = 0.5, high = 1,
                     describe = function(v) return percent(v) .. " for panels, cards, the launcher and the OSD" end },
      style_slider { id = "roundness", title = "Corners", icon = icons.corners, low = 0, high = 2, step = 0.05,
                     describe = function(v) return v < 0.05 and "Square" or v < 0.75 and "Slightly rounded"
                       or v < 1.25 and "Rounded (the default)" or "Extra round" end },
    },
    ui.section { "Fonts",
      font_row { key = "sans", title = "Interface", icon = icons.font, default = "Nunito",
                 subtitle = "Pick one, or type families in order of preference, then Enter" },
      font_row { key = "mono", title = "Monospace", icon = icons.mono, default = "JetBrains Mono,monospace",
                 subtitle = "For code, and numbers that line up" },
    },
    ui.section { "Motion",
      switch_row { id = "animations", title = "Animations", icon = icons.motion,
                   subtitle = function(on) return on and "Things slide, grow and fade"
                                                    or "Everything jumps straight to its place" end,
                   on = function() return get("callia", "animation", "enabled", true) end,
                   set = function(on) set("callia", "animation", "enabled", tostring(on)) end },
      choice_row { id = "speed", title = "Speed", icon = icons.speed,
                   options = { { "0.5", "Slow" }, { "1", "Normal" }, { "1.5", "Fast" }, { "2", "Faster" } },
                   value = function() return format(get("callia", "animation", "speed", 1)) end,
                   set = function(v) set("callia", "animation", "speed", v) end },
    },
  }
end

-- Bar: callia.conf's [bar], which bar.lua reads.

local function bar()
  return {
    ui.section { "Layout",
      choice_row { id = "shape", title = "Shape", icon = icons.shape,
                   subtitle = function()
                     return get("callia", "bar", "layout", "island") == "capsules"
                       and "The workspaces, the clock and the status apart, the wallpaper between them"
                       or "One island across the top"
                   end,
                   options = { { "island", "Island" }, { "capsules", "Capsules" } },
                   value = function() return get("callia", "bar", "layout", "island") end,
                   set = function(v) set("callia", "bar", "layout", v) end },
      switch_row { id = "numbers", title = "Workspace numbers", icon = icons.numbers,
                   subtitle = function(on) return on and "Each workspace's number in its dot" or "Plain dots" end,
                   on = function() return get("callia", "bar", "workspace_numbers", false) end,
                   set = function(on) set("callia", "bar", "workspace_numbers", tostring(on)) end },
      choice_row { id = "height", title = "Height", icon = icons.height,
                   options = { { "30", "Compact" }, { "34", "Normal" }, { "40", "Tall" } },
                   value = function() return get("callia", "bar", "height", 34) end,
                   set = function(v) set("callia", "bar", "height", v) end },
    },
    ui.section { "Clock",
      choice_row { id = "hours", title = "Hours", icon = icons.clock,
                   subtitle = function()
                     local twelve = get("callia", "bar", "hours", 24) == 12
                     local seconds = get("callia", "bar", "seconds", false)
                     return "Now " .. clock.format((twelve and "%-I:%M" or "%H:%M") .. (seconds and ":%S" or "")
                                                   .. (twelve and " %p" or ""))
                   end,
                   options = { { "24", "24-hour" }, { "12", "12-hour" } },
                   value = function() return get("callia", "bar", "hours", 24) end,
                   set = function(v) set("callia", "bar", "hours", v) end },
      switch_row { id = "seconds", title = "Seconds", icon = icons.seconds,
                   on = function() return get("callia", "bar", "seconds", false) end,
                   set = function(on) set("callia", "bar", "seconds", tostring(on)) end },
    },
  }
end

-- Notifications: callia.conf's [notifications], and do not disturb.

local function notifications_page()
  return {
    ui.section { "Cards",
      switch_row { id = "dnd", title = "Do not disturb", icon = icons.dnd,
                   subtitle = function(on) return on and "Only critical ones show; the rest wait in the history"
                                                    or "Cards show as they come" end,
                   on = function() return conf.value(conf.parse(watched.dnd.value), "", "dnd", false) end,
                   set = function(on) exec.run("callia msg history dnd " .. (on and "on" or "off")) end },
      choice_row { id = "timeout", title = "Cards stay", icon = icons.timer,
                   subtitle = "Low urgency ones for a little less; critical ones until dismissed",
                   options = { { "2", "2 s" }, { "4", "4 s" }, { "6", "6 s" }, { "10", "10 s" } },
                   value = function() return format(get("callia", "notifications", "timeout", 4)) end,
                   set = function(v) set("callia", "notifications", "timeout", v) end },
      choice_row { id = "visible", title = "At once", icon = icons.stack,
                   subtitle = "More wait for a place",
                   options = { { "2", "2" }, { "3", "3" }, { "4", "4" }, { "6", "6" } },
                   value = function() return get("callia", "notifications", "max_visible", 4) end,
                   set = function(v) set("callia", "notifications", "max_visible", v) end },
      choice_row { id = "history", title = "History keeps", icon = icons.history,
                   options = { { "50", "50" }, { "100", "100" }, { "200", "200" }, { "500", "500" } },
                   value = function() return get("callia", "notifications", "history", 100) end,
                   set = function(v) set("callia", "notifications", "history", v) end },
    },
    ui.section { "History",
      link_row { id = "open-history", title = "Open the history", icon = icons.bell,
                 subtitle = "Also the bell in the bar",
                 on_click = function() exec.run("callia msg history show") end },
    },
  }
end

-- Wallpaper: wall's selection and wall.conf.

local modes = { { "fill", "Fill" }, { "fit", "Fit" }, { "center", "Center" }, { "stretch", "Stretch" } }

-- The selection file: WALL1, SET, the mode and the path, each ending in a NUL.
local function selection()
  local fields = {}
  for field in (watched.selection.value or ""):gmatch("([^%z]*)%z") do fields[#fields + 1] = field end
  if fields[1] ~= "WALL1" or fields[2] ~= "SET" then return nil end
  return { mode = fields[3], path = fields[4] }
end

local function wallpaper_page()
  return {
    ui.section { "Wallpaper",
      function()
        local current = selection()
        local name = current and current.path and current.path:match("([^/]+)$")
        return ui.row {
          id = "choose", title = "Wallpaper", leading = icons.image,
          subtitle = (name and name .. ". " or "") .. "The colours follow it (Super+W)",
          trailing = ui.button { "Choose", icon = icons.wallpaper,
                                 on_click = function() exec.run("callia msg wallpapers show") end },
        }
      end,
      function()
        local current = selection()
        if not current or not current.path or current.path == "" then return nil end
        return ui.row {
          id = "mode", title = "Fit", leading = icons.fit,
          subtitle = "How it meets the screen",
          trailing = ui.segmented {
            id = "mode:choice", value = current.mode, options = modes,
            on_change = function(v) exec.run("wall --set " .. quote(current.path) .. " --mode " .. v) end,
          },
        }
      end,
      field_row { id = "background", title = "Background", icon = icons.colour, width = 120,
                  subtitle = "Around a fitted or centred one, as #353535",
                  value = function() return get("wall", "wallpaper", "background", "#353535") end,
                  set = function(text)
                    if not text:match("^#%x%x%x%x%x%x$") then return end
                    set("wall", "wallpaper", "background", text)
                    exec.run("wall --reload")
                  end },
    },
    ui.section { "Picker",
      field_row { id = "folders", title = "Folders", icon = icons.folder, width = 280,
                  subtitle = "Where the picker looks; commas between them",
                  value = function() return get("wall", "browser", "directories", "~/Pictures/Wallpapers") end,
                  set = function(text)
                    if not text:match("%S") then return end
                    set("wall", "browser", "directories", text)
                    exec.run("callia msg wallpapers rescan")
                  end },
      switch_row { id = "recursive", title = "Include subfolders", icon = icons.subfolders,
                   on = function() return get("wall", "browser", "recursive", true) end,
                   set = function(on)
                     set("wall", "browser", "recursive", tostring(on))
                     exec.run("callia msg wallpapers rescan")
                   end },
    },
  }
end

-- Windows: dwl.conf's [gaps], [appearance] and [theme].

local function dwl_slider(t)
  t.file = "dwl"
  t.step = 1
  t.value = function() return get("dwl", t.section, t.keys[1], t.default) end
  t.set = function(v)
    for _, key in ipairs(t.keys) do set("dwl", t.section, key, math.floor(v + 0.5)) end
  end
  t.describe = t.describe or function(v) return math.floor(v + 0.5) .. " px" end
  return slider_row(t)
end

local function windows()
  return {
    ui.section { "Gaps",
      switch_row { id = "gaps", title = "Gaps", icon = icons.gaps,
                   subtitle = "Room between windows, and around them (Super+Shift+G)",
                   on = function() return get("dwl", "gaps", "enabled", true) end,
                   set = function(on) set("dwl", "gaps", "enabled", tostring(on)) end },
      dwl_slider { id = "inner", title = "Between windows", icon = icons.inner, section = "gaps",
                   keys = { "inner_horizontal", "inner_vertical" }, default = 8, low = 0, high = 32 },
      dwl_slider { id = "outer", title = "Around them", icon = icons.outer, section = "gaps",
                   keys = { "outer_horizontal", "outer_vertical" }, default = 8, low = 0, high = 32 },
      switch_row { id = "smart", title = "Smart gaps", icon = icons.smart,
                   subtitle = "None while a window is alone",
                   on = function() return get("dwl", "gaps", "smart", false) end,
                   set = function(on) set("dwl", "gaps", "smart", tostring(on)) end },
    },
    ui.section { "Borders",
      dwl_slider { id = "border", title = "Width", icon = icons.border, section = "appearance",
                   keys = { "border_width" }, default = 2, low = 0, high = 8,
                   describe = function(v)
                     v = math.floor(v + 0.5)
                     return v == 0 and "None" or v .. " px"
                   end },
      switch_row { id = "border-colours", title = "Colours from the wallpaper", icon = icons.palette,
                   subtitle = function(on) return on and "The focused window's border in the accent"
                                                    or "dwl's own colours" end,
                   on = function() return get("dwl", "theme", "source", "manual") == "wallpaper" end,
                   set = function(on) set("dwl", "theme", "source", on and "wallpaper" or "manual") end },
    },
  }
end

-- Screenshots: shot.conf.

local function shot_switch(t)
  t.on = function() return get("shot", t.section, t.key, t.default) end
  t.set = function(on) set("shot", t.section, t.key, tostring(on)) end
  return switch_row(t)
end

local function screenshots()
  return {
    ui.section { "Saving",
      field_row { id = "shots", title = "Folder", icon = icons.folder, width = 240,
                  subtitle = "Where Print saves them",
                  value = function() return get("shot", "save", "directory", "~/Pictures/Screenshots") end,
                  set = function(text) if text:match("%S") then set("shot", "save", "directory", text) end end,
                  extra = ui.icon_button {
                    icons.open, id = "shots:open",
                    on_click = function()
                      local folder = get("shot", "save", "directory", "~/Pictures/Screenshots"):gsub("^~", home)
                      exec.run("mkdir -p " .. quote(folder) .. " && xdg-open " .. quote(folder))
                    end,
                  } },
      shot_switch { id = "clipboard", title = "Copy to the clipboard", icon = icons.clipboard,
                    section = "save", key = "clipboard", default = true },
      shot_switch { id = "notify", title = "Show a notification", icon = icons.bell,
                    subtitle = "With buttons to open it or show it in the folder",
                    section = "save", key = "notify", default = true },
      shot_switch { id = "view", title = "Open each one", icon = icons.open,
                    section = "save", key = "open", default = false },
    },
    ui.section { "Capturing",
      shot_switch { id = "cursor", title = "Include the pointer", icon = icons.pointer,
                    section = "capture", key = "cursor", default = false },
    },
  }
end

-- Devices: the shell's panels.

local function devices()
  return {
    ui.section { "Devices",
      function()
        local output = audio.output
        return link_row {
          id = "sound", title = "Sound", icon = icons.sound,
          subtitle = output.present and ((output.name or "Output") .. ", " .. (output.muted and "muted" or percent(output.volume)))
                     or "No output",
          on_click = function() exec.run("callia msg mixer show") end,
        }
      end,
      function()
        return link_row {
          id = "bluetooth", title = "Bluetooth", icon = icons.bluetooth,
          subtitle = not bluetooth.present and "No adapter" or not bluetooth.powered and "Off"
                     or bluetooth.connected > 0 and ("Connected to " .. (bluetooth.device or "a device")) or "On",
          on_click = function() exec.run("callia msg bluetooth show") end,
        }
      end,
      function()
        return link_row {
          id = "wifi", title = "Wi-Fi", icon = icons.wifi,
          subtitle = network.kind == "wifi" and network.ssid and ("Connected to " .. network.ssid)
                     or network.kind == "ethernet" and "On ethernet" or network.connected and "Connected"
                     or "Not connected",
          on_click = function() exec.run("callia msg wifi show") end,
        }
      end,
    },
  }
end

local function about()
  return {
    ui.section { "callia " .. callia.version,
      ui.row {
        id = "conf", title = "callia.conf", leading = icons.file,
        subtitle = "The look, the bar and notifications, as a file",
        trailing = ui.button { "Open", kind = "text",
                               on_click = function() exec.run("xdg-open " .. quote(paths.callia)) end },
      },
      ui.row {
        id = "folder", title = "Components", leading = icons.folder,
        subtitle = "Save a file there and callia runs it again",
        trailing = ui.button { "Open", kind = "text",
                               on_click = function() exec.run("xdg-open " .. quote(callia.directory)) end },
      },
    },
  }
end

local pages = {
  { "appearance", "Appearance", icons.appearance, appearance },
  { "bar", "Bar", icons.bar, bar },
  { "notifications", "Notifications", icons.notifications, notifications_page },
  { "wallpaper", "Wallpaper", icons.wallpaper, wallpaper_page },
  { "windows", "Windows", icons.windows, windows },
  { "screenshots", "Screenshots", icons.screenshots, screenshots },
  { "devices", "Devices", icons.devices, devices },
  { "about", "About", icons.about, about },
}

-- Each page built once: its rows are bindings of their own.
local built = {}
for _, page in ipairs(pages) do
  local column = { padding = { 4, 28, 28, 28 }, gap = 22, align = "stretch" }
  for _, section in ipairs(page[4]()) do column[#column + 1] = section end
  built[page[1]] = Column(column)
end

local current = callia.keep("page", "appearance")

local function sidebar()
  local entries = { width = 220, padding = { 20, 12 }, gap = 2, align = "stretch" }
  entries[#entries + 1] = Row { padding = { 6, 16, 18, 16 },
                                ui.text("Settings", { size = 22, weight = "bold" }) }
  for _, page in ipairs(pages) do
    local id = page[1]
    entries[#entries + 1] = function()
      return ui.nav { page[3], page[2], id = "nav:" .. id, selected = current.value == id,
                      on_click = function() current.value = id end }
    end
  end
  return Column(entries)
end

local title_of = {}
for _, page in ipairs(pages) do title_of[page[1]] = page[2] end

return Window {
  title = "Settings",
  app_id = "callia.settings",
  size = { 880, 660 },
  min_size = { 680, 460 },
  -- Tab and Shift+Tab move through the controls; Return or Space clicks.
  on_key = ui.keys { ["ctrl+q"] = callia.quit, ["ctrl+w"] = callia.quit },

  Row {
    self = "stretch", background = style.window, align = "stretch", padding = { 12, 12, 12, 0 },
    sidebar(),
    function()
      local id = current.value
      if not built[id] then id = "appearance" end
      return Column {
        id = "page:" .. id, grow = 1, align = "stretch",
        background = style.tone(0.03), radius = style.round(24),
        enter = { opacity = 0, translate_y = 8 },
        animate = { opacity = style.soft, translate_y = style.quick },
        Row { padding = { 26, 28, 14, 28 },
              ui.text(title_of[id], { size = 24, weight = "bold" }) },
        Scroll { id = "scroll:" .. id, grow = 1, built[id] },
      }
    end,
  },
}
