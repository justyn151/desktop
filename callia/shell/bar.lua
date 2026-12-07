-- The bar: a floating island along the top, or three capsules, in the
-- spirit of Material 3. Under livia in floating mode it's a taskbar along
-- the bottom instead: the start button, a button per window, then the
-- workspaces, the status and the clock.
-- Save this file and callia redraws it; every colour follows the wallpaper.
--
--   left    the workspaces            (taskbar: start, then the windows)
--   centre  the clock (click for the date); what's playing (taskbar: between
--           the windows and the workspaces)
--   right   notifications, Bluetooth, network, volume, battery
--
-- What's playing: play or pause in a ring that fills as the track goes,
-- wavy while it plays, in its cover's colour; the title and artist. Click
-- the ring to play or pause, the rest for the dashboard; right-click for the
-- next track, scroll for the next or previous one.
--
-- Taskbar: a window's button focuses it, or minimizes it when it's the
-- focused one; middle-click closes it. One asking for attention pulses.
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
local taskbar_height = conf.get("bar", "taskbar_height", 44)       -- The taskbar's, in floating mode.
local titles = conf.get("bar", "titles", true)                     -- The taskbar's windows with titles, or icons alone.
local icon_size = math.max(16, math.min(48, conf.get("bar", "icon_size", 26))) -- The taskbar's app icons.
taskbar_height = math.max(taskbar_height, icon_size + 20)          -- Grown to fit them.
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
  apps = "apps", window = "select_window",
}

-- livia in floating mode: the taskbar along the bottom. Anywhere else
-- (tiling, dwl) the bar along the top.
local function taskbar_mode() return compositor.mode() == "floating" end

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
  local morph = { width = spring { stiffness = 380, damping = 28 }, height = quick, background = soft,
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
      if button == "left" then callia.send("history", "toggle") else notifications.toggle_dnd() end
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
        animate = { scale = spring { stiffness = 500, damping = 22 } },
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

-- What's playing, flat in the bar like the chips beside it: play or pause
-- in a ring that fills as the track goes (gently wavy while it plays), in
-- its cover's colour, then the title and artist.
local function media_pill()
  if media_mode ~= "bar" or not media.present or not media.title then return nil end
  local scheme = media.seed and callia.scheme(media.seed)
  local accent = scheme and scheme.primary or primary
  local length = media.length
  local progress = (length and length > 0) and math.min(1, media.position / length) or 0
  local playing = media.playing
  local ring = 24
  return chip {
    id = "media", gap = 8, padding = { 0, 10, 0, 3 },
    enter = { opacity = 0 }, exit = { opacity = 0 },
    animate = { width = style.slide, background = soft, scale = quick, opacity = soft },
    on_click = closing(function(button)
      if button == "right" then media.next() else dashboard("media") end
    end, "dashboard"),
    on_scroll = function(steps) if steps > 0 then media.next() else media.previous() end end,
    Box {
      id = "media-ring", width = ring, height = ring, justify = "center", align = "center", cursor = "pointer",
      on_click = function(button) if button ~= "right" then media.play_pause() end end,
      Arc { width = ring, height = ring, from = 0, to = math.max(0.02, progress), thickness = 2.5, color = accent,
            track = callia.alpha(accent, 0.22), amplitude = playing and 0.9 or 0, waves = 7,
            speed = playing and 0.25 or 0, animate = { to = quick, amplitude = style.slide } },
      Icon { playing and "pause" or "play_arrow", size = 14, fill = 1, color = accent },
    },
    ui.fade_text(media.title, { id = "media:title", raw = true, font = font, weight = 600, size = 13, color = on_surface,
                                max_width = 200, wrap = true, max_lines = 1 }),
    media.artist and ui.fade_text(media.artist, { id = "media:artist", raw = true, font = font, size = 12,
                                                  color = on_variant, max_width = 120, wrap = true, max_lines = 1 })
      or false,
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
local function surface_box(t, from_bottom)
  local h = from_bottom and taskbar_height or height
  t.radius = t.radius or style.round(h / 2)
  t.background = style.glass and clear or surface
  t.border, t.border_color = style.glass and 0 or 1, style.outline
  t.shadow = style.shadow
  t.enter = { translate_y = from_bottom and (h + margin) or -(h + margin), opacity = 0 }
  t.animate = { translate_y = spring { stiffness = 260, damping = 24 }, opacity = soft }
  local frost = style.frost(from_bottom and 18 or height / 2)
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

-- The taskbar (livia, floating mode)

local button_height = taskbar_height - 10

-- Windows asking for attention pulse: every button that's urgent swaps
-- between the urgent colour and its own, all in step.
local pulse = state(false)
callia.every(0.7, function()
  for _, w in ipairs(compositor.windows()) do
    if w.urgent then pulse.value = not pulse.value return end
  end
  pulse.value = false
end)

-- The start button: the launcher, which opens above it.
local start = Box {
  id = "start",
  width = button_height, height = button_height, radius = style.round(14),
  background = style.primary_container,
  hovered = { background = style.hover(style.primary_container, style.on_primary_container) },
  pressed = { scale = 0.92, radius = style.round(button_height / 2) },
  animate = { background = soft, scale = quick, radius = quick },
  on_click = closing(function() callia.send("launcher", "toggle") end),
  Icon { icons.apps, size = math.floor(icon_size * 0.8), fill = 1, color = style.on_primary_container },
}

local function window_button(w)
  local app = apps.for_window(w.app_id)
  local title = w.title ~= "" and w.title or (app and app.name) or w.app_id
  local urgent = w.urgent and pulse.value
  local ink = w.minimized and on_variant or on_surface
  -- Icons alone: the title shows over the icon once the pointer rests there.
  local tip = not titles and ui.tip(title, { key = "win" .. w.id, place = taskbar_mode() and "above" or "below" })
  -- The focused window's container is one indicator that travels from
  -- button to button as the focus moves (ui.indicator); the buttons slide to
  -- their new places when a window comes or goes.
  return Box {
    id = "win" .. w.id,
    on_hover = tip and tip.on_hover or nil,
    height = button_height, width = not titles and button_height or nil,
    radius = style.round(12),
    background = urgent and callia.alpha(danger, 0.32) or clear,
    hovered = not w.focused and { background = layer_hover } or nil,
    pressed = style.squeeze(12, 0.95),
    enter = { opacity = 0, scale = 0.8 },
    exit = { opacity = 0, scale = 0.8 },
    animate = { radius = style.quick, background = soft, scale = quick, opacity = soft, width = quick, position = style.slide },
    on_click = closing(function(button)
      if tip then tip.hide() end
      if button == "middle" then compositor.close(w.id)
      elseif w.focused and not w.minimized then compositor.minimize(w.id)
      else compositor.focus(w.id) end
    end),
    w.focused and not urgent and ui.indicator("taskbar:focus", style.round(12), container) or nil,
    Column {
    id = "win" .. w.id .. ":content", self = "stretch",
    padding = { 0, titles and 10 or 0 }, gap = 0,
    justify = "center", align = not titles and "center" or nil,
    Row {
      gap = 8, align = "center",
      app and app.icon and Image { app.icon, width = icon_size, height = icon_size, fit = "contain",
                                   opacity = w.minimized and 0.55 or 1 }
        or Icon { icons.window, size = math.floor(icon_size * 0.9), color = ink },
      titles and Text { title, font = font .. (w.focused and ":semibold" or ""), size = 13, color = ink,
                        max_width = 180, wrap = true, max_lines = 1 } or nil,
    },
    -- Under it: a pill, long for the focused window, a dot for the others,
    -- none when minimized.
    Box {
      self = "center",
      width = w.focused and 18 or 5, height = 3, radius = style.round(1.5),
      background = w.minimized and clear
        or w.urgent and danger
        or w.focused and primary or callia.alpha(on_surface, 0.35),
      translate_y = 4,
      animate = { width = spring { stiffness = 380, damping = 28 }, background = soft },
    },
    },
    tip and tip.popup or nil,
  }
end

local function window_buttons()
  local list = {}
  for _, w in ipairs(compositor.windows()) do list[#list + 1] = window_button(w) end
  return list
end

local taskbar_workspaces = Row {
  id = "tb-workspaces",
  height = 26, radius = style.round(13), padding = { 0, 6 },
  on_scroll = function(steps) step_workspace(steps) end,
  workspace_dots,
}

local function taskbar()
  return surface_box({
    id = "taskbar",
    self = "stretch",
    radius = style.round(18),
    on_click = bar_click,
    cursor = "default",
    Row {
      self = "stretch",
      padding = { 0, 5 },
      gap = 6,
      align = "center",
      start,
      Box { width = 1, height = button_height - 14, background = style.outline },
      Row { id = "windows", gap = 4, align = "center", window_buttons },
      Spacer {},
      media_pill,
      Spacer {},
      show.workspaces and taskbar_workspaces or false,
      status,
      clock_chip,
    },
    bar_menu,
  }, true)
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

-- Built once, here: the surfaces' frost keeps state of its own.
local taskbar_box, top_box = taskbar(), top_bar()
local centre_capsule = capsules and capsule("centre", clock_chip, "center") or nil

return Layer {
  anchor = function() return taskbar_mode() and "bottom" or "top" end,
  height = function() return (taskbar_mode() and taskbar_height or height) + 2 * margin end,
  exclusive = function() return (taskbar_mode() and taskbar_height or height) + margin + 2 end,
  padding = { margin, margin + 2, margin, margin + 2 },
  function() return taskbar_mode() and taskbar_box or top_box end,
  -- The clock, centred on the screen whatever the sides hold.
  function() return not taskbar_mode() and centre_capsule or nil end,
}
