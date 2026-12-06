-- The bar: a floating island along the top, or three capsules, in the
-- spirit of Material 3.
-- Save this file and callia redraws it; every colour follows the wallpaper.
--
--   left    the workspaces
--   centre  the clock (click for the date)
--   right   notifications, Bluetooth, network, volume, battery
--
-- Workspaces: click to go, right-click to add or take one from the view,
-- scroll to step through. The status icons all work alike: click for the
-- panel, right-click for the quick switch (do not disturb, Bluetooth, Wi-Fi,
-- mute); scroll the volume to change it. Hover them for more. Right-click
-- the bar itself for its menu: the wallpaper, do not disturb, Settings.

-- callia.conf's [bar] (Settings sets them):
local conf = require "conf"
local height = conf.get("bar", "height", 34)                         -- The bar's own height.
local workspace_numbers = conf.get("bar", "workspace_numbers", false) -- Each workspace's number in its dot, or plain dots.
local capsules = conf.get("bar", "layout", "island") == "capsules"   -- One island, or a capsule per group.
local time_format = (conf.get("bar", "hours", 24) == 12 and "%-I:%M" or "%H:%M")
  .. (conf.get("bar", "seconds", false) and ":%S" or "")
  .. (conf.get("bar", "hours", 24) == 12 and " %p" or "")

local font = style.font
local margin = 6    -- Around it; the bottom one leaves room for its shadow.

-- Colours, as Material 3 builds them from a few roles.
local tone = style.tone
-- The island (or each capsule) is frosted glass over the wallpaper, or solid: callia.conf's
-- [style] glass and tint.
local surface = style.surface
local container = style.container
local on_surface = style.on_surface
local on_variant = style.on_variant
local primary = style.primary
local on_primary = style.on_primary
local layer_hover = callia.alpha(theme.foreground, 0.09)
local clear = style.clear

-- Material Design icons from the Nerd Font.
local icons = {
  wifi = { "\u{f092f}", "\u{f091f}", "\u{f0922}", "\u{f0925}", "\u{f0928}" },
  wifi_off = "\u{f092e}",
  ethernet = "\u{f0200}",
  bluetooth = "\u{f00af}", bluetooth_on = "\u{f00b1}", bluetooth_off = "\u{f00b2}",
  volume = { "\u{f057f}", "\u{f0580}", "\u{f057e}" }, volume_off = "\u{f0581}",
  battery = { "\u{f007a}", "\u{f007b}", "\u{f007c}", "\u{f007d}", "\u{f007e}",
              "\u{f007f}", "\u{f0080}", "\u{f0081}", "\u{f0082}", "\u{f0079}" },
  charging = "\u{f0084}",
  bell = "\u{f009a}", bell_off = "\u{f009b}",
  wallpaper = "\u{f0e09}", settings = "\u{f0493}", check = "\u{f012c}",
}

local quick = style.quick
local soft = style.soft

local function label(text, extra)
  local t = { text, font = font .. ":semibold", size = 13, color = on_surface }
  for k, v in pairs(extra or {}) do t[k] = v end
  return Text(t)
end

-- A round button with Material's state layer: tinted on hover, pressed in
-- a little on click. Its width springs as its content changes.
local function chip(t)
  t.height = t.height or 26
  t.padding = t.padding or { 0, 9 }
  t.radius = style.round(13)
  t.gap = t.gap or 6
  t.background = t.background or clear
  t.hovered = t.hovered or { background = layer_hover }
  t.pressed = { scale = 0.94 }
  t.clip = true
  t.animate = { width = quick, background = soft, scale = quick }
  return Row(t)
end

-- The panels that drop from the bar sit below it, so it stays clickable
-- while one is open: a click anywhere on the bar closes them and still
-- does what it does, leaving open only the panel it opens.
local panels = { "mixer", "bluetooth", "wifi", "history" }
local function hide_panels(keep)
  for _, name in ipairs(panels) do
    if name ~= keep then callia.send(name, "hide") end
  end
end
local function closing(f, keep)
  return function(...) hide_panels(keep) return f(...) end
end

-- What the pointer is over, for chips that say more on hover.
local hovering = {
  network = state(false), bluetooth = state(false), battery = state(false),
}
-- A chip's label opens on hover and stays open while the pointer is
-- anywhere on the status capsule; they all close when it leaves. Labels
-- closing as the pointer crossed chips would slide the chips under it.
local function hover(name) return function(inside) if inside then hovering[name].value = true end end end
local function leave_status(inside)
  if inside then return end
  for _, s in pairs(hovering) do s.value = false end
end
local show_date = callia.keep("show_date", false)

-- Left

-- Dots for the workspaces: the one in view is a wide pill in the primary
-- colour, ones with windows are filled, empty ones are faint. Workspaces
-- past the fifth show only once something is on them.
local function workspace_dots()
  local list = {}
  local last = 5
  for _, w in ipairs(compositor.workspaces()) do
    if w.active or w.occupied or w.urgent then last = math.max(last, w.index) end
  end
  for _, w in ipairs(compositor.workspaces()) do
    if w.index <= last then
      local colour = w.active and primary
        or w.urgent and theme.urgent
        or w.occupied and callia.alpha(on_surface, 0.55)
        or callia.alpha(on_surface, 0.18)
      list[#list + 1] = Box {
        id = "ws" .. w.index,
        padding = workspace_numbers and { 4, 1 } or { 9, 3 }, -- A bigger target than the dot.
        on_click = closing(function(button)
          if button == "right" then compositor.toggle_view(w.index) else compositor.view(w.index) end
        end),
        workspace_numbers and Box {
          id = "dot" .. w.index,
          width = w.active and 30 or 18, height = 18, radius = style.round(9),
          background = w.active and primary or w.urgent and theme.urgent
            or w.occupied and callia.alpha(on_surface, 0.16) or clear,
          hovered = not w.active and { background = callia.alpha(on_surface, 0.24) } or nil,
          animate = { width = spring { stiffness = 380, damping = 28 }, background = soft },
          Text { tostring(w.index), font = font .. ":bold", size = 11,
                 color = (w.active or w.urgent) and on_primary
                   or w.occupied and on_surface or callia.alpha(on_surface, 0.4) },
        } or Box {
          id = "dot" .. w.index,
          width = w.active and 22 or 8, height = 8, radius = style.round(4),
          background = colour,
          hovered = not w.active and { background = callia.alpha(on_surface, 0.8) } or nil,
          animate = { width = spring { stiffness = 380, damping = 28 }, background = soft },
        },
      }
    end
  end
  return list
end

-- Scrolling steps through the workspaces, wrapping at the ends.
local function step_workspace(steps)
  local list, current = compositor.workspaces(), nil
  for _, w in ipairs(list) do
    if w.active then current = steps > 0 and w.index or (current or w.index) end
  end
  if not current or #list == 0 then return end
  local target = (current - 1 + (steps > 0 and 1 or -1)) % #list + 1
  compositor.view(target)
end

local workspaces = Row {
  id = "workspaces",
  height = 26, radius = style.round(13), padding = { 0, 6 },
  background = not capsules and container or nil, -- A capsule is the surface itself.
  on_scroll = function(steps) step_workspace(steps) end,
  workspace_dots,
}

-- Centre

local clock_chip = chip {
  id = "clock",
  padding = { 0, 14 },
  gap = 8,
  background = not capsules and container or nil,
  hovered = not capsules and { background = tone(0.16) } or nil,
  on_click = closing(function() show_date.value = not show_date.value end),
  Text { function() return clock.format(time_format) end, font = font .. ":bold", size = 14, color = on_surface },
  function()
    if not show_date.value then return nil end
    return label(clock.format("%A, %-d %B"), { color = on_variant, enter = { opacity = 0 } })
  end,
}

-- Right

local function notifications_chip()
  if not notifications.present then return nil end
  local unread = notifications.unread
  return chip {
    id = "notifications",
    on_click = closing(function(button)
      if button == "left" then callia.send("history", "toggle") else notifications.toggle_dnd() end
    end, "history"),
    Box {
      Icon { notifications.dnd and icons.bell_off or icons.bell, size = 16,
             color = notifications.dnd and on_variant or on_surface },
      -- A dot while there's something unread.
      unread > 0 and not notifications.dnd and Box {
        id = "badge",
        width = 7, height = 7, radius = style.round(3.5), background = primary,
        translate_x = 6, translate_y = -6,
        enter = { scale = 0 },
        animate = { scale = spring { stiffness = 500, damping = 22 } },
      } or nil,
    },
  }
end

local function bluetooth_chip()
  if not bluetooth.present then return nil end
  local device = bluetooth.device
  local icon = not bluetooth.powered and icons.bluetooth_off or device and icons.bluetooth_on or icons.bluetooth
  local text = device and (device .. (bluetooth.battery and ("  " .. bluetooth.battery .. "%") or ""))
    or (bluetooth.powered and "On" or "Off")
  return chip {
    id = "bluetooth",
    on_hover = hover("bluetooth"),
    on_click = closing(function(button)
      if button == "right" then bluetooth.set_powered(not bluetooth.powered) else callia.send("bluetooth", "toggle") end
    end, "bluetooth"),
    Icon { icon, size = 16, color = bluetooth.powered and on_surface or on_variant },
    hovering.bluetooth.value and label(text, { enter = { opacity = 0 } }) or nil,
  }
end

local function network_chip()
  local icon, text
  if not network.present or not network.connected then
    icon, text = icons.wifi_off, "Offline"
  elseif network.kind == "wifi" then
    local s = network.strength or 0
    icon, text = icons.wifi[math.min(5, s // 20 + 1)], network.ssid or "Wi-Fi"
  elseif network.kind == "ethernet" then
    icon, text = icons.ethernet, "Ethernet"
  else
    icon, text = icons.ethernet, "Connected"
  end
  return chip {
    id = "network",
    on_hover = hover("network"),
    on_click = closing(function(button)
      if button == "right" then network.set_wifi(not network.wifi.enabled) else callia.send("wifi", "toggle") end
    end, "wifi"),
    Icon { icon, size = 16, color = network.connected and on_surface or on_variant },
    hovering.network.value and label(text, { enter = { opacity = 0 } }) or nil,
  }
end

local function volume_chip()
  local out = audio.output
  if not out.present then return nil end
  local percent = math.floor(out.volume * 100 + 0.5)
  local icon = out.muted and icons.volume_off or icons.volume[percent < 34 and 1 or percent < 67 and 2 or 3]
  return chip {
    id = "volume",
    -- Muting with the mixer open leaves it open, to show it.
    on_click = closing(function(button)
      if button == "right" then audio.toggle_muted() else callia.send("mixer", "toggle", "output") end
    end, "mixer"),
    on_scroll = function(steps) audio.change_volume(-steps * 0.05) end,
    -- Muted: the crossed speaker, dimmed like the other off states.
    Icon { icon, size = 16, color = out.muted and on_variant or on_surface },
    label(percent .. "%", { color = out.muted and on_variant or on_surface }),
  }
end

local function battery_chip()
  if not battery.present then return nil end
  local p = battery.percent
  local low = p <= 15 and not battery.charging and not battery.plugged
  local icon = battery.charging and icons.charging or icons.battery[math.max(1, math.min(10, math.ceil(p / 10)))]
  local details
  if hovering.battery.value then
    local s = battery.seconds
    details = s and string.format("%d:%02d %s", s // 3600, s // 60 % 60, battery.charging and "to full" or "left")
      or battery.status
  end
  return chip {
    id = "battery",
    on_hover = hover("battery"),
    background = low and callia.alpha(theme.urgent, 0.2) or nil,
    Icon { icon, size = 16, color = low and theme.urgent or battery.charging and primary or on_surface },
    label(p .. "%"),
    details and label(details, { color = on_variant, enter = { opacity = 0 } }) or nil,
  }
end

local status = Row {
  id = "status",
  on_hover = leave_status,
  height = 30, radius = style.round(15), padding = { 0, 2 }, gap = 0,
  background = not capsules and container or nil,
  notifications_chip, bluetooth_chip, network_chip, volume_chip, battery_chip,
}

-- The island's surface, edge and shadow, sliding down into place when
-- callia starts: around the whole bar, or around one group as a capsule.
local function surface_box(t)
  t.radius = style.round(height / 2)
  t.background = style.glass and clear or surface
  t.border, t.border_color = style.glass and 0 or 1, style.outline
  t.shadow = style.shadow
  t.enter = { translate_y = -(height + margin), opacity = 0 }
  t.animate = { translate_y = spring { stiffness = 260, damping = 24 }, opacity = soft }
  local frost = style.frost(height / 2)
  if frost then table.insert(t, 1, frost) end
  return Box(t)
end

-- The bar's menu: a right-click where there's no chip opens it at the pointer.
local menu_open = state(false)

local function menu_item(id, icon, text, action, ticked)
  return Row {
    id = id, height = 36, padding = { 0, 12 }, gap = 12, radius = style.round(10),
    hovered = { background = layer_hover },
    on_click = function() menu_open.value = false action() end,
    Icon { icon, size = 16, color = on_variant },
    Text { text, font = font, size = 13, color = on_surface },
    Spacer {},
    ticked and Icon { icons.check, size = 16, color = primary } or nil,
  }
end

local function bar_menu()
  if not menu_open.value then return nil end
  return Popup {
    id = "bar-menu", place = "pointer",
    on_close = function() menu_open.value = false end,
    min_width = 220, padding = 6, gap = 2, radius = style.round(16),
    background = surface, border = 1, border_color = style.outline,
    origin_y = 0,
    enter = { opacity = 0, scale = 0.96, translate_y = -4 },
    exit = { opacity = 0 },
    animate = { opacity = ease { duration = 0.12 }, scale = quick, translate_y = quick },
    menu_item("menu-wallpaper", icons.wallpaper, "Change wallpaper", function() callia.send("wallpapers", "show") end),
    notifications.present and menu_item("menu-dnd", icons.bell_off, "Do not disturb",
                                        notifications.toggle_dnd, notifications.dnd) or nil,
    menu_item("menu-settings", icons.settings, "Settings", function() apps.run("callia app settings") end),
  }
end

-- A click on the bar between the chips closes the panels; a right-click opens the menu.
local function bar_click(button)
  hide_panels()
  if button == "right" then menu_open.value = true end
end

local function capsule(id, content, place)
  return surface_box { id = id, self = place, height = height, Row { padding = { 0, 4 }, content } }
end

local layer = {
  anchor = "top",
  height = height + 2 * margin,
  exclusive = height + margin + 2,
  padding = { margin, margin + 2, margin, margin + 2 },
}

if capsules then
  -- Three capsules with the wallpaper between them: the workspaces on the
  -- left, the clock in the centre, the status on the right.
  layer[1] = Row {
    self = "stretch",
    on_click = bar_click, -- Between and around the capsules too.
    cursor = "default",
    capsule("left", workspaces),
    Spacer {},
    capsule("right", status),
    bar_menu,
  }
  -- The clock, centred on the screen whatever the sides hold.
  layer[2] = capsule("centre", clock_chip, "center")
else
  layer[1] = surface_box {
    id = "island",
    self = "stretch",
    on_click = bar_click, -- Between and around the chips too.
    cursor = "default",
    Row {
      self = "stretch",
      padding = { 0, 4 },
      gap = 8,
      workspaces,
      Spacer {},
      status,
    },
    -- The clock, centred on the island whatever the sides hold.
    clock_chip,
    bar_menu,
  }
end

return Layer(layer)
