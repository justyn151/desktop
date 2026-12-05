-- The bar: a floating island along the top, in the spirit of Material 3.
-- Save this file and caliv redraws it; every colour follows the wallpaper.
--
--   left    the workspaces
--   centre  the clock (click for the date)
--   right   notifications, Bluetooth, network, volume, battery
--
-- Workspaces: click to go, right-click to add or take one from the view,
-- scroll to step through. The status icons all work alike: click for the
-- panel, right-click for the quick switch (do not disturb, Bluetooth, Wi-Fi,
-- mute); scroll the volume to change it. Hover them for more.

local font = theme.sans -- caliv.conf's [font] sans
local height = 34   -- The island's own height.
local margin = 6    -- Around it; the bottom one leaves room for its shadow.
local workspace_numbers = false -- Each workspace's number in its dot, or plain dots.

-- Colours, as Material 3 builds them from a few roles.
local function tone(level) return caliv.mix(theme.background, theme.foreground, level) end
local frost = true  -- The island is frosted glass over the wallpaper; false for a plain surface.
local surface = caliv.alpha(tone(0.04), frost and 0.32 or 0.94)
local container = tone(0.10)
local on_surface = theme.foreground
local on_variant = caliv.alpha(theme.foreground, 0.62)
local primary = theme.accent
local on_primary = theme.background
local layer_hover = caliv.alpha(theme.foreground, 0.09)
local clear = caliv.alpha(theme.foreground, 0)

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
}

local quick = spring { stiffness = 420, damping = 34 }
local soft = ease { duration = 0.18 }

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
  t.radius = 13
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
    if name ~= keep then caliv.send(name, "hide") end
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
local show_date = caliv.keep("show_date", false)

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
        or w.occupied and caliv.alpha(on_surface, 0.55)
        or caliv.alpha(on_surface, 0.18)
      list[#list + 1] = Box {
        id = "ws" .. w.index,
        padding = workspace_numbers and { 4, 1 } or { 9, 3 }, -- A bigger target than the dot.
        on_click = closing(function(button)
          if button == "right" then compositor.toggle_view(w.index) else compositor.view(w.index) end
        end),
        workspace_numbers and Box {
          id = "dot" .. w.index,
          width = w.active and 30 or 18, height = 18, radius = 9,
          background = w.active and primary or w.urgent and theme.urgent
            or w.occupied and caliv.alpha(on_surface, 0.16) or clear,
          hovered = not w.active and { background = caliv.alpha(on_surface, 0.24) } or nil,
          animate = { width = spring { stiffness = 380, damping = 28 }, background = soft },
          Text { tostring(w.index), font = font .. ":bold", size = 11,
                 color = (w.active or w.urgent) and on_primary
                   or w.occupied and on_surface or caliv.alpha(on_surface, 0.4) },
        } or Box {
          id = "dot" .. w.index,
          width = w.active and 22 or 8, height = 8, radius = 4,
          background = colour,
          hovered = not w.active and { background = caliv.alpha(on_surface, 0.8) } or nil,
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
  height = 26, radius = 13, padding = { 0, 6 },
  background = container,
  on_scroll = function(steps) step_workspace(steps) end,
  workspace_dots,
}

-- Centre

local clock_chip = chip {
  id = "clock",
  padding = { 0, 14 },
  gap = 8,
  background = container,
  hovered = { background = tone(0.16) },
  on_click = closing(function() show_date.value = not show_date.value end),
  Text { function() return clock.format("%H:%M") end, font = font .. ":bold", size = 14, color = on_surface },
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
      if button == "left" then caliv.send("history", "toggle") else notifications.toggle_dnd() end
    end, "history"),
    Box {
      Icon { notifications.dnd and icons.bell_off or icons.bell, size = 16,
             color = notifications.dnd and on_variant or on_surface },
      -- A dot while there's something unread.
      unread > 0 and not notifications.dnd and Box {
        id = "badge",
        width = 7, height = 7, radius = 3.5, background = primary,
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
      if button == "right" then bluetooth.set_powered(not bluetooth.powered) else caliv.send("bluetooth", "toggle") end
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
      if button == "right" then network.set_wifi(not network.wifi.enabled) else caliv.send("wifi", "toggle") end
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
      if button == "right" then audio.toggle_muted() else caliv.send("mixer", "toggle", "output") end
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
    background = low and caliv.alpha(theme.urgent, 0.2) or nil,
    Icon { icon, size = 16, color = low and theme.urgent or battery.charging and primary or on_surface },
    label(p .. "%"),
    details and label(details, { color = on_variant, enter = { opacity = 0 } }) or nil,
  }
end

local status = Row {
  id = "status",
  on_hover = leave_status,
  height = 30, radius = 15, padding = { 0, 2 }, gap = 0,
  background = container,
  notifications_chip, bluetooth_chip, network_chip, volume_chip, battery_chip,
}

-- Frosted glass: the wallpaper behind the bar, blurred, under the tint. It
-- follows the wallpaper's transition. Windows never go under the bar, so
-- what's behind it is the wallpaper.
local glass_from = state(nil)
local glass_done
caliv.on_change(function() return wallpaper.soft or "" end, function(_, before)
  glass_from.value = before ~= "" and before or nil
  if glass_done then glass_done:stop() end
  glass_done = caliv.after(2.7, function() glass_from.value = nil end)
end)

local function glass(radius)
  return function()
    local image = frost and wallpaper.soft
    if not image then return nil end
    local from = glass_from.value
    return Image {
      image, id = image, fit = "screen", self = "stretch", radius = radius,
      width = 0, height = 0, -- Stretched to the capsule; its own size would set the capsule's.
      previous = from, map = from and wallpaper.map or nil,
      enter = from and { progress = 0 } or { opacity = 0 },
      animate = from and { progress = ease { duration = 2.6, curve = "in-out" } } or { opacity = soft },
    }
  end
end

-- The tint over the glass, with the edge.
local function tint(radius)
  return frost and Box {
    self = "stretch", radius = radius, background = surface,
    border = 1, border_color = caliv.alpha(on_surface, 0.08),
  } or nil
end

return Layer {
  anchor = "top",
  height = height + 2 * margin,
  exclusive = height + margin + 2,
  padding = { margin, margin + 2, margin, margin + 2 },

  -- The island, sliding down into place when caliv starts.
  Box {
    id = "island",
    self = "stretch",
    on_click = function() hide_panels() end, -- Between and around the chips too.
    cursor = "default",
    radius = height / 2,
    background = frost and clear or surface,
    border = frost and 0 or 1, border_color = caliv.alpha(on_surface, 0.06),
    shadow = { y = 2, blur = 10, color = "#00000050" },
    enter = { translate_y = -(height + margin), opacity = 0 },
    animate = { translate_y = spring { stiffness = 260, damping = 24 }, opacity = soft },

    glass(height / 2),
    tint(height / 2),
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
  },
}
