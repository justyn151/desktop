-- The bar: a floating island along the top, or three capsules, in the
-- spirit of Material 3, the same in floating and tiling mode. In floating
-- mode the windows are in the dock (dock.lua).
-- Save this file and callia redraws it; every colour follows the wallpaper.
--
--   left    the workspaces
--   centre  the clock (click for the date); what's playing
--   right   notifications, Bluetooth, network, volume, battery
--
-- What's playing: play or pause in a ring that fills as the track goes,
-- wavy while it plays, in its cover's colour; the title and artist. Click
-- the ring to play or pause, the rest for the dashboard; right-click for the
-- next track, scroll for the next or previous one.
--
-- Workspaces: click to go, right-click to add or take one from the view,
-- scroll to step through. The status icons all work alike: click for the
-- dashboard (the bell for the notifications), right-click for the quick
-- switch (do not disturb, Bluetooth, Wi-Fi, mute); scroll the volume to
-- change it. Hover them for more. Right-click
-- the bar itself for its menu: the wallpaper, do not disturb, Settings.

-- callia.conf's [bar] (Settings sets them):
local conf = require "conf"
local ui = require "ui"
local player = require "player"
local height = conf.get("bar", "height", 34)                         -- The bar's own height.
local workspace_numbers = conf.get("bar", "workspace_numbers", false) -- Each workspace's number in its dot, or plain dots.
local capsules = conf.get("bar", "layout", "island") == "capsules"   -- One island, or a capsule per group.
local show = {                                                     -- What the bar shows (Settings, Bar).
  workspaces = conf.get("bar", "workspaces", true),
  notifications = conf.get("bar", "notifications", true),
  bluetooth = conf.get("bar", "bluetooth", true),
  network = conf.get("bar", "network", true),
  volume_percent = conf.get("bar", "volume_percent", true),
  battery_percent = conf.get("bar", "battery_percent", true),
  date = conf.get("bar", "date", false),                            -- Always beside the time.
}
local workspaces_shown = math.max(1, conf.get("bar", "workspaces_shown", 5)) -- At least these, the rest once used.
local media_mode = conf.get("bar", "media", "island")             -- What's playing: "island" (island.lua), "bar" or "off".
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
local layer_hover = style.hover(style.surface, on_surface)
local clear = style.clear
local danger = style.danger

-- Material Symbols, by name.
local icons = {
  wifi = { "signal_wifi_0_bar", "network_wifi_1_bar", "network_wifi_2_bar", "network_wifi_3_bar", "signal_wifi_4_bar" },
  wifi_off = "signal_wifi_off",
  ethernet = "lan",
  bluetooth = "bluetooth", bluetooth_on = "bluetooth_connected", bluetooth_off = "bluetooth_disabled",
  volume = { "volume_mute", "volume_down", "volume_up" }, volume_off = "volume_off",
  battery = { "battery_0_bar", "battery_1_bar", "battery_1_bar", "battery_2_bar", "battery_3_bar",
              "battery_3_bar", "battery_4_bar", "battery_5_bar", "battery_6_bar", "battery_full" },
  charging = "battery_charging_full",
  bell = "notifications", bell_off = "notifications_off",
  wallpaper = "wallpaper", settings = "settings", check = "check",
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
  t.pressed = style.squeeze(13, 0.94)
  t.clip = true
  -- Labels unfold on the default spring: the fast one overshoots and snaps.
  t.animate = t.animate or { width = style.slide, background = soft, scale = quick, radius = quick }
  return Row(t)
end

-- The panels that drop from the bar sit below it, so it stays clickable
-- while one is open: a click anywhere on the bar closes them and still
-- does what it does, leaving open only the panel it opens.
local panels = { "dashboard", "mixer", "bluetooth", "wifi", "history" }
local function hide_panels(keep)
  for _, name in ipairs(panels) do
    if name ~= keep then callia.send(name, "hide") end
  end
end
local function closing(f, keep)
  return function(...) hide_panels(keep) return f(...) end
end
-- The dashboard grows out of the chip that opened it.
local function dashboard(from) callia.send("dashboard", "toggle", ui.from(from)) end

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

-- The workspaces as shapes that morph as they change: the one in view a
-- wide pill in the primary colour, ones with windows a filled cookie, empty
-- ones a faint circle; one asking for attention in the danger colour.
-- Workspaces past workspaces_shown show only once something is on them. With
-- workspace_numbers, each is its number in the shape.
local function workspace_dots()
  local list = {}
  local last = workspaces_shown
  for _, w in ipairs(compositor.workspaces()) do
    if w.active or w.occupied or w.urgent then last = math.max(last, w.index) end
  end
  local morph = { width = style.slide, height = quick, background = soft,
                  shape = style.morph, scale = quick }
  for _, w in ipairs(compositor.workspaces()) do
    if w.index <= last then
      local big = workspace_numbers
      local shape = w.active and "pill" or (w.occupied or w.urgent) and "cookie4" or "circle"
      local size = big and 20 or (w.active and 10 or (w.occupied or w.urgent) and 11 or 7)
      local background = w.active and primary or w.urgent and danger
        or w.occupied and (big and style.secondary_container or callia.alpha(on_surface, 0.6))
        or (big and clear or callia.alpha(on_surface, 0.2))
      list[#list + 1] = Box {
        id = "ws" .. w.index,
        height = big and 26 or 22, padding = { 0, big and 1 or 3 }, justify = "center", align = "center", -- A bigger target.
        on_click = closing(function(button)
          if button == "right" then compositor.toggle_view(w.index) else compositor.view(w.index) end
        end),
        Box {
          id = "dot" .. w.index,
          width = w.active and (big and 32 or 24) or size, height = size, shape = shape,
          justify = "center", align = "center", background = background,
          hovered = not w.active and { scale = 1.25 } or nil,
          animate = morph,
          big and Text { tostring(w.index), font = font, weight = 700, size = 11,
                         color = w.active and on_primary or w.urgent and style.on_danger
                           or w.occupied and style.on_secondary_container or callia.alpha(on_surface, 0.5) } or false,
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
  -- Even on both sides, so its hover highlight sits centred on the time.
  padding = { 0, 12 },
  gap = 8,
  background = not capsules and container or nil,
  hovered = not capsules and { background = tone(0.16) } or nil,
  on_click = closing(function() show_date.value = not show_date.value end),
  -- Google Sans Flex's narrow, rounded digits (style.type.digits_bold, small).
  -- Its digits roll as they change.
  function()
    return ui.roll { clock.format(time_format), id = "clock:time", font = font, size = 16, weight = 750, stretch = 62,
                     round = 100, color = on_surface }
  end,
  function()
    if not (show_date.value or show.date) then return nil end
    return label(clock.format("%A, %-d %B"), { color = on_variant, enter = { opacity = 0 } })
  end,
}

-- Right

local function notifications_chip()
  if not show.notifications or not notifications.present then return nil end
  local unread = notifications.unread
  return chip {
    id = "notifications",
    on_click = closing(function(button)
      if button == "left" then callia.send("history", "toggle", ui.from("notifications")) else notifications.toggle_dnd() end
    end, "history"),
    Box {
      Icon { notifications.dnd and icons.bell_off or icons.bell, size = 16, fill = 1,
             color = notifications.dnd and on_variant or on_surface },
      -- A dot while there's something unread.
      unread > 0 and not notifications.dnd and Box {
        id = "badge",
        width = 7, height = 7, radius = style.round(3.5), background = primary,
        translate_x = 6, translate_y = -6,
        enter = { scale = 0 },
        animate = { scale = quick },
      } or nil,
    },
  }
end

local function bluetooth_chip()
  if not show.bluetooth or not bluetooth.present then return nil end
  local device = bluetooth.device
  local icon = not bluetooth.powered and icons.bluetooth_off or device and icons.bluetooth_on or icons.bluetooth
  local text = device and (device .. (bluetooth.battery and ("  " .. bluetooth.battery .. "%") or ""))
    or (bluetooth.powered and "On" or "Off")
  return chip {
    id = "bluetooth",
    on_hover = hover("bluetooth"),
    on_click = closing(function(button)
      if button == "right" then bluetooth.set_powered(not bluetooth.powered) else dashboard("bluetooth") end
    end, "dashboard"),
    Icon { icon, size = 16, fill = 1, color = bluetooth.powered and on_surface or on_variant },
    hovering.bluetooth.value and label(text, { enter = { opacity = 0 } }) or nil,
  }
end

local function network_chip()
  if not show.network then return nil end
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
      if button == "right" then network.set_wifi(not network.wifi.enabled) else dashboard("network") end
    end, "dashboard"),
    Icon { icon, size = 16, fill = 1, color = network.connected and on_surface or on_variant },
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
    -- Muting with the dashboard open leaves it open, to show it.
    on_click = closing(function(button)
      if button == "right" then audio.toggle_muted() else dashboard("volume") end
    end, "dashboard"),
    on_scroll = function(steps) audio.change_volume(-steps * 0.05) end,
    -- Muted: the crossed speaker, dimmed like the other off states.
    Icon { icon, size = 16, fill = 1, color = out.muted and on_variant or on_surface },
    show.volume_percent and label(percent .. "%", { color = out.muted and on_variant or on_surface }) or nil,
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
    on_click = closing(function(button) if button ~= "right" then dashboard("battery") end end, "dashboard"),
    background = low and callia.alpha(danger, 0.2) or nil,
    -- The battery glyphs stand upright, 7 px wide in a 16 px square: boxed
    -- to their own width, so the chip isn't wider on both sides than the rest.
    Box {
      width = 9, height = 16, justify = "center", align = "center",
      Icon { icon, size = 16, fill = 1, color = low and danger or battery.charging and primary or on_surface },
    },
    show.battery_percent and label(p .. "%") or nil,
    details and label(details, { color = on_variant, enter = { opacity = 0 } }) or nil,
  }
end

-- What's playing: the island's compact form as a pill of its own, in its
-- cover's colours (the cover, the title, bars dancing to the sound), washed
-- from the left as the track goes. The cover plays and pauses; elsewhere a
-- click opens the dashboard, a right-click skips, scrolling steps.
if media_mode == "bar" then player.showing("bar", true) end

local function media_pill()
  if media_mode ~= "bar" or not media.present or not media.title then return nil end
  return Box {
    id = "media", cursor = "pointer",
    enter = { opacity = 0, scale = 0.9 }, exit = { opacity = 0, scale = 0.9 },
    pressed = { scale = 0.97 },
    animate = { opacity = soft, scale = quick },
    on_click = closing(function(button)
      if button == "right" then media.next() else dashboard("media") end
    end, "dashboard"),
    on_scroll = function(steps) if steps > 0 then media.next() else media.previous() end end,
    player.compact { id = "media-pill", height = math.max(26, math.min(height - 4, 32)), width = 200,
                     pill = true, fill = true, cover_click = true },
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
  t.radius = t.radius or style.round(height / 2)
  t.background = style.glass and clear or surface
  t.border, t.border_color = style.glass and 0 or 1, style.outline
  t.shadow = style.shadow
  t.enter = { translate_y = -(height + margin), opacity = 0 }
  t.animate = { translate_y = style.slide, opacity = soft }
  local frost = style.frost(height / 2)
  if frost then table.insert(t, 1, frost) end
  return Box(t)
end

-- The bar's menu: a right-click where there's no chip opens it at the pointer.
local menu_open = state(false)

-- Made in the binding, so do not disturb's tick follows it.
local function bar_menu()
  local items = {
    id = "bar-menu", open = menu_open, place = "pointer", width = 220, icons = true,
    { "Change wallpaper", icon = icons.wallpaper, on_click = function() callia.send("wallpapers", "show") end },
  }
  if notifications.present then
    items[#items + 1] = { "Do not disturb", icon = icons.bell_off, selected = notifications.dnd,
                          trailing = notifications.dnd and "On" or nil,
                          on_click = function() notifications.toggle_dnd() end }
  end
  items[#items + 1] = "-"
  items[#items + 1] = { "Settings", icon = icons.settings, on_click = function() apps.run("callia app settings") end }
  return ui.menu(items)()
end

-- A click on the bar between the chips closes the panels; a right-click opens the menu.
local function bar_click(button)
  hide_panels()
  if button == "right" then menu_open.value = true end
end

local function capsule(id, content, place)
  return surface_box { id = id, self = place, height = height, Row { padding = { 0, 4 }, content } }
end

-- The top bar

local function top_bar()
  if capsules then
    -- Three capsules with the wallpaper between them: the workspaces on the
    -- left, the clock in the centre, the status on the right.
    return Row {
      self = "stretch",
      on_click = bar_click, -- Between and around the capsules too.
      cursor = "default",
      show.workspaces and capsule("left", workspaces) or false,
      Spacer {},
      media_pill,
      capsule("right", status),
      bar_menu,
    }
  end
  return surface_box {
    id = "island",
    self = "stretch",
    on_click = bar_click, -- Between and around the chips too.
    cursor = "default",
    Row {
      self = "stretch",
      padding = { 0, 4 },
      gap = 8,
      show.workspaces and workspaces or false,
      Spacer {},
      media_pill,
      status,
    },
    -- The clock, centred on the island whatever the sides hold.
    clock_chip,
    bar_menu,
  }
end

return Layer {
  anchor = "top",
  height = height + 2 * margin,
  exclusive = height + margin + 2,
  padding = { margin, margin + 2, margin, margin + 2 },
  top_bar(),
  -- The clock, centred on the screen whatever the sides hold.
  capsules and capsule("centre", clock_chip, "center") or nil,
}
