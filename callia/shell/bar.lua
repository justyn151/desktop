-- The bar: modules in three sections along an edge, in the spirit of
-- Material 3. In floating mode the windows are in the dock (dock.lua).
-- Save this file and callia redraws it; every colour follows the wallpaper.
--
-- Its style, callia.conf's [bar] style:
--   floating  one bar along the edge, a gap from it (the default)
--   island    each capsule apart, the wallpaper between them
--   latch     against the edge, the full width, its inner corners curving
--             into the screen's sides
-- Its edge, [bar] edge: top, bottom, left or right (floating mode; tiling
-- keeps the top). On a side the bar is a column: the workspaces stack, the
-- clock stacks its hours over its minutes, the status shows only icons.
--
-- What it shows, one line per section, the brackets a capsule:
--   start = workspaces
--   centre = clock
--   end = media (bell bluetooth network volume battery)
-- The modules: workspaces, clock, media, bell, bluetooth, network, volume,
-- battery. A module on its own is a capsule of its own.
--
-- What's playing ([bar] media = bar): play or pause in a ring that fills as
-- the track goes; the title and artist. Click the ring to play or pause, the
-- rest for the dashboard; right-click for the next track, scroll for the
-- next or previous one.
--
-- Workspaces: click to go, right-click to add or take one from the view,
-- scroll to step through. The status icons: by default a click opens the
-- dashboard (the clock its calendar, the bell the notifications), a
-- right-click is the quick switch (do not disturb, Bluetooth, Wi-Fi, mute);
-- scroll the volume to change it. Each module's click, right-click and
-- wheel are [bar] click_MODULE, right_MODULE, scroll_MODULE (below, by
-- behaviour()). Hover them for more. Right-click the bar itself for its menu:
-- the wallpaper, do not disturb, Settings.

-- callia.conf's [bar] (Settings sets them):
local conf = require "conf"
local ui = require "ui"
local timefmt = require "timefmt"
local player = require "player"
local layout = require "barlayout"
local look = layout.look()                                         -- Style, edge, sizes: lib/barlayout.lua.
local sections = layout.sections()                                 -- What's where.
local thickness = look.thickness                                   -- The bar's own height (its width on a side).
local workspace_numbers = conf.get("bar", "workspace_numbers", false) -- Each workspace's number in its dot, or plain dots.
-- A look per module: [bar] workspaces_style (expressive, dots, numbers,
-- pills), clock_style (plain, pill, accent), battery_style (icon, pill, ring).
local workspaces_style = conf.get("bar", "workspaces_style", workspace_numbers and "numbers" or "expressive")
local clock_style = conf.get("bar", "clock_style", "plain")
local battery_style = conf.get("bar", "battery_style", "icon")
workspace_numbers = workspaces_style == "numbers" or workspaces_style == "pills"
local workspaces_shown = math.max(1, conf.get("bar", "workspaces_shown", 5)) -- At least these, the rest once used.
local show = {
  volume_percent = conf.get("bar", "volume_percent", true),
  battery_percent = conf.get("bar", "battery_percent", true),
  date = conf.get("bar", "date", false),                            -- Always beside the time.
  next_event = conf.get("bar", "next_event", false),                -- Today's next event beside the time.
}
local media_mode = conf.get("bar", "media", "island")             -- What's playing: "island" (island.lua), "bar" or "off".
local twelve = timefmt.twelve() -- [clock] hours, lib/timefmt.lua.
local time_format = (twelve and "%-I:%M" or "%H:%M")
  .. (conf.get("bar", "seconds", false) and ":%S" or "")
  .. (twelve and " %p" or "")

local font = style.font
local icon_size = look.icon_size

-- Colours, as Material 3 builds them from a few roles.
local tone = style.tone
-- The bar's theme ([bar] theme) gives its fill and what's drawn on it.
local colors = layout.colors(look.theme)
-- The capsules on it: the container, or under a theme a tone of its fill.
local container = look.theme == "surface" and style.container or callia.mix(colors.fill, colors.ink, 0.1)
local on_surface = colors.ink
local on_variant = colors.muted
local primary = colors.accent
local on_primary = colors.on_accent
local layer_hover = style.hover(colors.fill, on_surface)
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
  play = "play_arrow", pause = "pause",
  wallpaper = "wallpaper", settings = "settings", edit = "edit", check = "check",
  grip = "drag_indicator", remove = "delete",
}

local quick = style.quick
local soft = style.soft

-- The edge the bar is on now: its own in floating mode, the top in tiling.
local function edge() return compositor.mode() == "floating" and look.edge or "top" end

local function label(text, extra)
  local t = { text, font = font .. ":semibold", size = 13, color = on_surface }
  for k, v in pairs(extra or {}) do t[k] = v end
  return Text(t)
end

-- A round button with Material's state layer: tinted on hover, pressed in
-- a little on click. Its width springs as its content changes. On a side
-- it's a square, the width of the bar's column.
local function chip(t, side)
  if side then
    t.width = t.width or 26
    t.padding = t.padding or { 5, 0 }
    t.justify, t.align = "center", "center"
  else
    t.height = t.height or 26
    t.padding = t.padding or { 0, 9 }
  end
  t.radius = style.round(13)
  t.gap = t.gap or 6
  t.background = t.background or clear
  t.hovered = t.hovered or { background = layer_hover }
  t.pressed = style.squeeze(13, 0.94)
  t.clip = true
  -- Labels unfold on the default spring: the fast one overshoots and snaps.
  t.animate = t.animate or { width = style.slide, height = style.slide, background = soft, scale = quick, radius = quick }
  return (side and Column or Row)(t)
end

-- The panels that open from the bar sit beside it, so it stays clickable
-- while one is open: a click anywhere on the bar closes them and still
-- does what it does, leaving open only the panel it opens.
local panels = { "dashboard", "mixer", "bluetooth", "wifi", "history", "calendar" }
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
-- anywhere on its capsule; they all close when it leaves. Labels closing as
-- the pointer crossed chips would slide the chips under it.
local function hover(name) return function(inside) if inside then hovering[name].value = true end end end
local function leave_capsule(inside)
  if inside then return end
  for _, s in pairs(hovering) do s.value = false end
end
-- The clock opens its panel (calendar.lua): the month and the agenda.

-- Today's next event, or the one on now, for [bar] next_event: "Stand-up
-- in 12 min", "Stand-up 16:00", "Stand-up now".
local function next_event()
  clock.format("%H:%M")
  local now = os.time()
  local t = os.date("*t", now)
  local night = os.time { year = t.year, month = t.month, day = t.day + 1, hour = 0 }
  local best
  for _, i in ipairs(calendar.range(now, night)) do
    if i.kind == "event" and not i.all_day and (i.finish or i.start) > now and (not best or i.start < best.start) then
      best = i
    end
  end
  if not best then return nil end
  local name = (best.summary and best.summary ~= "") and best.summary or "(No title)"
  if #name > 24 then name = name:sub(1, 22):gsub("[\128-\191]*$", ""):gsub("[\192-\255]$", "") .. "…" end
  local left = best.start - now
  if left <= 0 then return name .. " now" end
  if left < 3600 then return name .. " in " .. math.max(1, left // 60) .. " min" end
  return name .. " " .. os.date(twelve and "%I:%M %p" or "%H:%M", best.start):gsub("^0", "")
end

-- Cards on hover: rest the pointer on the clock, the battery, the network,
-- the volume or what's playing and a card of more opens beside the bar
-- after a moment; it stays while the pointer is on the chip or the card,
-- and closes a little after it leaves both. [bar] hover_cards = false
-- turns them all off; hover_clock, hover_battery, hover_network,
-- hover_volume and hover_media each one's own.
local hover_cards = conf.get("bar", "hover_cards", true)
local function card_on(name) return conf.get("bar", "hover_" .. name, hover_cards) end
local card_open = state(nil)
local card_pinned = state(nil) -- A card a click opened (the player): it stays until a click elsewhere.
local card_timer
local card_quiet -- A chip clicked: its card waits until the pointer has left it.
local function card_stop() if card_timer then card_timer:stop() card_timer = nil end end
local function card_hover(name)
  return function(inside)
    if card_pinned.value or not card_on(name) then return end -- None over a held one.
    card_stop()
    if not inside and card_quiet == name then card_quiet = nil end
    if inside and card_quiet == name then return end
    if inside then
      if card_open.value ~= name then
        card_timer = callia.after(card_open.value and 0.05 or 0.35, function() card_timer = nil card_open.value = name end)
      end
    else
      card_timer = callia.after(0.3, function() card_timer = nil card_open.value = nil end)
    end
  end
end
local function both(a, b) return function(inside) a(inside) b(inside) end end

-- The clock opens its panel (calendar.lua): the month and the agenda. Its
-- hover card goes, and stays away until the pointer leaves the clock.
local function calendar_panel(id)
  card_stop()
  card_quiet = "clock"
  card_open.value = nil
  callia.send("calendar", "toggle", ui.from(id or "clock"))
end

-- What a click, a right-click and the wheel do on each module, callia.conf's
-- [bar] (Settings › Bar › Behaviour):
--   click_MODULE   panel (its own: the calendar, the notifications, the
--                  Bluetooth and Wi-Fi menus, the mixer, the player),
--                  dashboard or none
--   right_MODULE   switch (do not disturb, Bluetooth, Wi-Fi, mute, the next
--                  track), panel, dashboard or none
--   scroll_MODULE  true or false: the volume, the tracks, the workspaces
local behaviour_defaults = {
  click = { clock = "panel", bell = "panel", bluetooth = "dashboard", network = "dashboard", volume = "dashboard",
            battery = "dashboard", media = "panel" },
  right = { bell = "switch", bluetooth = "switch", network = "switch", volume = "switch", media = "switch" },
}
local function behaviour(kind, module)
  return conf.get("bar", kind .. "_" .. module, behaviour_defaults[kind][module] or "none")
end
local function scrolls(module) return conf.get("bar", "scroll_" .. module, true) end
local panel_of = { clock = "calendar", bell = "history", bluetooth = "bluetooth", network = "wifi", volume = "mixer" }
local chip_of = { bell = "notifications" }
local switches = {
  bell = function() notifications.toggle_dnd() end,
  bluetooth = function() bluetooth.set_powered(not bluetooth.powered) end,
  network = function() network.set_wifi(not network.wifi.enabled) end,
  volume = function() audio.toggle_muted() end,
  media = function() media.next() end,
}
local function act(module, what)
  local id = chip_of[module] or module
  if what == "dashboard" then
    hide_panels("dashboard")
    dashboard(id)
  elseif what == "panel" and module == "media" then
    -- The player: the media card, held open.
    hide_panels()
    card_stop()
    if card_pinned.value == "media" then
      card_pinned.value, card_open.value = nil, nil
    else
      card_pinned.value, card_open.value = "media", "media"
    end
  elseif what == "panel" and panel_of[module] then
    local name = panel_of[module]
    hide_panels(name)
    if name == "calendar" then calendar_panel(id)
    elseif name == "mixer" then callia.send("mixer", "toggle", "output", ui.from(id))
    else callia.send(name, "toggle", ui.from(id)) end
  elseif what == "switch" and switches[module] then
    -- A panel showing what's switched stays open, to show it.
    hide_panels(panel_of[module] == "history" and "history" or "dashboard")
    switches[module]()
  else
    hide_panels()
  end
end
local function module_click(module)
  return function(button) act(module, behaviour(button == "right" and "right" or "click", module)) end
end

-- A card: the surface beside the bar, a title, what's in it.
local card_place = { top = "below", bottom = "above", left = "right", right = "left" }
local function card(name, width, ...)
  local content = { ... }
  return function()
    if card_open.value ~= name then return nil end
    local column = {
      id = "card:" .. name, width = width, padding = 16, gap = 12, align = "stretch",
      radius = style.round(24), background = style.surface, shadow = style.shadow_high,
      on_hover = card_hover(name),
      enter = { opacity = 0, scale = 0.94, translate_y = edge() == "bottom" and 8 or -8 },
      exit = { opacity = 0, scale = 0.96 },
      animate = { opacity = style.fade, scale = style.slide, translate_y = style.slide },
    }
    for _, c in ipairs(content) do column[#column + 1] = c end
    if card_pinned.value == name then
      -- Held open: it takes clicks, and a click elsewhere closes it.
      return Popup { place = card_place[edge()] or "below", offset = 10,
                     on_close = function() card_pinned.value, card_open.value = nil, nil end, Column(column) }
    end
    return Popup { passive = true, hover = true, place = card_place[edge()] or "below", offset = 10, Column(column) }
  end
end

local function card_title(icon, title, subtitle)
  return Row { gap = 10, align = "center",
    Box { width = 36, height = 36, shape = "cookie9", justify = "center", align = "center",
          background = style.primary_container,
          Icon { icon, size = 20, fill = 1, color = style.on_primary_container } },
    Column { gap = 0, grow = 1,
             ui.text(title, { size = 15, weight = "bold", marquee = true, max_width = 200 }),
             subtitle and ui.text(subtitle, { size = 12, color = on_variant }) or nil } }
end

local function card_row(label_text, value)
  return Row { gap = 8, align = "center",
               ui.text(label_text, { size = 13, color = on_variant, grow = 1 }),
               ui.text(value, { size = 13, weight = "semibold" }) }
end

local cards = {}
function cards.clock()
  return card("clock", 344,
    function()
      return Column { gap = 0,
        ui.roll { clock.format(twelve and "%-I:%M:%S %p" or "%H:%M:%S"), id = "card:time", font = font, size = 34,
                  weight = 700, stretch = 62, round = 100, color = on_surface },
        ui.text(clock.format("%A, %-d %B %Y"), { size = 13, color = on_variant }) }
    end,
    ui.text("Click for the month and what's on", { size = 12, color = on_variant }))
end

function cards.battery()
  return card("battery", 280, function()
    local p = battery.percent or 0
    local s = battery.seconds
    local left = s and string.format("%d h %02d min", s // 3600, s // 60 % 60)
    return Column { gap = 12, align = "stretch",
      card_title(battery.charging and icons.charging or icons.battery[math.max(1, math.min(10, math.ceil(p / 10)))],
                 p .. "%", battery.status),
      ui.progress { value = p / 100, width = 248, wavy = false },
      left and card_row(battery.charging and "Until full" or "Until empty", left) or nil,
      card_row("Plugged in", battery.plugged and "Yes" or "No") }
  end)
end

function cards.network()
  return card("network", 280, function()
    if not network.present or not network.connected then
      return card_title(icons.wifi_off, "Offline", network.wifi.enabled and "Not connected" or "Wi-Fi is off")
    end
    local wifi = network.kind == "wifi"
    return Column { gap = 12, align = "stretch",
      card_title(wifi and icons.wifi[math.min(5, (network.strength or 0) // 20 + 1)] or icons.ethernet,
                 wifi and (network.ssid or "Wi-Fi") or "Ethernet", "Connected"),
      wifi and card_row("Signal", (network.strength or 0) .. "%") or nil,
      ui.button { "Networks", kind = "tonal", size = "small", icon = "tune",
                  on_click = function() card_open.value = nil dashboard("network") end } }
  end)
end

function cards.volume()
  return card("volume", 300, function()
    local out, mic = audio.output, audio.input
    return Column { gap = 12, align = "stretch",
      card_title(out.muted and icons.volume_off or icons.volume[3], out.name or "Sound",
                 out.muted and "Muted" or (math.floor((out.volume or 0) * 100 + 0.5) .. "%")),
      ui.slider { id = "card:volume", width = 268, value = out.muted and 0 or out.volume or 0,
                  from = icons.volume_off, to = icons.volume[3], on_from = function() audio.toggle_muted() end,
                  on_change = function(v) audio.set_volume(v) end },
      mic.present and ui.slider { id = "card:mic", width = 268, value = mic.muted and 0 or mic.volume or 0,
                                  from = "mic_off", to = "mic", on_from = function() audio.toggle_input_muted() end,
                                  on_change = function(v) audio.set_input_volume(v) end } or nil,
      ui.button { "Mixer", kind = "tonal", size = "small", icon = "tune",
                  on_click = function() card_open.value = nil hide_panels("mixer") callia.send("mixer", "show") end } }
  end)
end

function cards.media()
  return card("media", 360, function()
    if not media.present then return nil end
    return player.card { id = "card:player", width = 328, padding = 0 }
  end)
end

-- The modules. Each takes whether the bar is on a side and returns a
-- widget, or nothing while it has nothing to show.
local modules = {}

-- The workspaces as shapes that morph as they change: the one in view a
-- wide pill in the primary colour (tall on a side), ones with windows a
-- filled cookie, empty ones a faint circle; one asking for attention in the
-- danger colour. Workspaces past workspaces_shown show only once something
-- is on them. With workspace_numbers, each is its number in the shape.
local function workspace_dots(side)
  local list = {}
  local last = workspaces_shown
  for _, w in ipairs(compositor.workspaces()) do
    if w.active or w.occupied or w.urgent then last = math.max(last, w.index) end
  end
  local morph = { width = style.slide, height = style.slide, background = soft,
                  shape = style.morph, scale = quick }
  for _, w in ipairs(compositor.workspaces()) do
    if w.index <= last then
      local big = workspace_numbers
      local shape = w.active and "pill" or (w.occupied or w.urgent) and "cookie4" or "circle"
      local size = big and 20 or (w.active and 10 or (w.occupied or w.urgent) and 11 or 7)
      local long = w.active and (big and 32 or 24) or size
      if workspaces_style == "dots" then
        -- The reference's: every one a dot of one size, the one in view a
        -- pill 1.5 dots long; the dots slide as it moves.
        shape, size = "pill", 8
        long = w.active and 12 or 8
      elseif workspaces_style == "pills" then
        shape, size, long = "pill", 20, w.active and 36 or 26
      end
      local background = w.active and primary or w.urgent and danger
        or w.occupied and (big and style.secondary_container or callia.alpha(on_surface, 0.6))
        or (big and clear or callia.alpha(on_surface, 0.2))
      list[#list + 1] = Box {
        id = "ws" .. w.index,
        width = side and (big and 26 or 22) or nil, height = not side and (big and 26 or 22) or nil,
        padding = side and { big and 1 or 3, 0 } or { 0, big and 1 or 3 }, -- A bigger target.
        justify = "center", align = "center",
        on_click = closing(function(button)
          if button == "right" then compositor.toggle_view(w.index) else compositor.view(w.index) end
        end),
        Box {
          id = "dot" .. w.index,
          width = side and size or long, height = side and long or size, shape = shape,
          justify = "center", align = "center", background = background,
          hovered = not w.active and { scale = 1.02 } or nil,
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

function modules.workspaces(side)
  return (side and Column or Row) {
    id = "workspaces",
    align = "center",
    padding = side and { 4, 0 } or { 0, 4 },
    on_scroll = scrolls("workspaces") and function(steps) step_workspace(steps) end or nil,
    function() return workspace_dots(side) end,
  }
end

-- The clock in Google Sans Flex's narrow, rounded digits; its digits roll
-- as they change. Click for the calendar panel. On a side, the hours over
-- the minutes.
function modules.clock(side)
  if side then
    local function part(id, format)
      return function()
        return ui.roll { clock.format(format), id = id, font = font, size = 15, weight = 750, stretch = 62,
                         round = 100, color = on_surface }
      end
    end
    return chip({
      id = "clock", gap = 0, padding = { 6, 0 },
      on_click = module_click("clock"),
      part("clock:hours", twelve and "%-I" or "%H"),
      part("clock:minutes", "%M"),
    }, true)
  end
  return chip {
    id = "clock",
    background = clock_style == "pill" and primary or nil,
    hovered = clock_style == "pill" and { background = style.hover(primary, on_primary) } or nil,
    on_hover = card_hover("clock"),
    cards.clock(),
    -- Even on both sides, so its hover highlight sits centred on the time.
    padding = { 0, 12 },
    gap = 8,
    on_click = module_click("clock"),
    function()
      if clock_style == "accent" then
        -- The hours in the accent, the rest plain.
        local hours, rest = clock.format(time_format):match("^(%d+)(.*)$")
        return Row { gap = 0, align = "center",
          ui.roll { hours or "", id = "clock:hours", font = font, size = 16, weight = 800, stretch = 62, round = 100,
                    color = primary },
          ui.roll { rest or "", id = "clock:rest", font = font, size = 16, weight = 650, stretch = 62, round = 100,
                    color = on_surface } }
      end
      return ui.roll { clock.format(time_format), id = "clock:time", font = font, size = 16, weight = 750, stretch = 62,
                       round = 100, color = clock_style == "pill" and on_primary or on_surface }
    end,
    function()
      if not show.date then return nil end
      return label(clock.format("%A, %-d %B"), { color = on_variant, enter = { opacity = 0 } })
    end,
    function()
      local text = show.next_event and next_event()
      if not text then return nil end
      return label(text, { color = on_variant, enter = { opacity = 0 }, max_lines = 1 })
    end,
  }
end

function modules.bell(side)
  return function()
    if not notifications.present then return nil end
    local unread = notifications.unread
    return chip({
      id = "notifications",
      on_click = module_click("bell"),
      Box {
        Icon { notifications.dnd and icons.bell_off or icons.bell, size = icon_size, fill = 1,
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
    }, side)
  end
end

function modules.bluetooth(side)
  return function()
    if not bluetooth.present then return nil end
    local device = bluetooth.device
    local icon = not bluetooth.powered and icons.bluetooth_off or device and icons.bluetooth_on or icons.bluetooth
    local text = device and (device .. (bluetooth.battery and ("  " .. bluetooth.battery .. "%") or ""))
      or (bluetooth.powered and "On" or "Off")
    return chip({
      id = "bluetooth",
      on_hover = hover("bluetooth"),
      on_click = module_click("bluetooth"),
      Icon { icon, size = icon_size, fill = 1, color = bluetooth.powered and on_surface or on_variant },
      not side and hovering.bluetooth.value and label(text, { enter = { opacity = 0 } }) or nil,
    }, side)
  end
end

function modules.network(side)
  return function()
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
    return chip({
      id = "network",
      on_hover = both(hover("network"), card_hover("network")),
      cards.network(),
      on_click = module_click("network"),
      Icon { icon, size = icon_size, fill = 1, color = network.connected and on_surface or on_variant },
      not side and hovering.network.value and label(text, { enter = { opacity = 0 } }) or nil,
    }, side)
  end
end

function modules.volume(side)
  return function()
    local out = audio.output
    if not out.present then return nil end
    local percent = math.floor(out.volume * 100 + 0.5)
    local icon = out.muted and icons.volume_off or icons.volume[percent < 34 and 1 or percent < 67 and 2 or 3]
    return chip({
      id = "volume",
      on_hover = card_hover("volume"),
      cards.volume(),
      on_click = module_click("volume"),
      on_scroll = scrolls("volume") and function(steps) audio.change_volume(-steps * 0.05) end or nil,
      -- Muted: the crossed speaker, dimmed like the other off states.
      Icon { icon, size = icon_size, fill = 1, color = out.muted and on_variant or on_surface },
      not side and show.volume_percent and label(percent .. "%", { color = out.muted and on_variant or on_surface }) or nil,
    }, side)
  end
end

-- The battery's look: its icon, a capsule filling with the level (the
-- number in it), or a ring round a bolt or the number.
local function battery_glyph(p, icon, low, side)
  local color = low and danger or battery.charging and primary or on_surface
  if battery_style == "pill" and not side then
    local w, h = 40, 18
    return Box {
      id = "battery:pill", width = w, height = h, radius = style.round(h / 2), clip = true,
      background = callia.alpha(on_surface, 0.18),
      Row { self = "stretch", Box { width = math.max(h, w * p / 100), self = "stretch", radius = style.round(h / 2),
                                    background = color, animate = { width = style.slide } }, Spacer {} },
      Text { tostring(p), font = font .. ":bold", size = 11, color = p > 45 and (low and style.on_danger or on_primary) or on_surface },
    }
  elseif battery_style == "ring" then
    local size = icon_size + 4
    return Box {
      id = "battery:ring", width = size, height = size, justify = "center", align = "center",
      Arc { width = size, height = size, from = 0, to = p / 100, thickness = 2.5, color = color,
            track = callia.alpha(on_surface, 0.18), animate = { to = style.slide } },
      battery.charging and Icon { "bolt", size = size - 8, fill = 1, color = color } or nil,
    }
  end
  return Box {
    width = math.ceil(icon_size * 9 / 16), height = icon_size, justify = "center", align = "center",
    Icon { icon, size = icon_size, fill = 1, color = color },
  }
end

function modules.battery(side)
  return function()
    if not battery.present then return nil end
    local p = battery.percent
    local low = p <= 15 and not battery.charging and not battery.plugged
    local icon = battery.charging and icons.charging or icons.battery[math.max(1, math.min(10, math.ceil(p / 10)))]
    local details
    if hovering.battery.value and not side then
      local s = battery.seconds
      details = s and string.format("%d:%02d %s", s // 3600, s // 60 % 60, battery.charging and "to full" or "left")
        or battery.status
    end
    return chip({
      id = "battery",
      on_hover = both(hover("battery"), card_hover("battery")),
      cards.battery(),
      on_click = module_click("battery"),
      background = low and callia.alpha(danger, 0.2) or nil,
      -- The battery glyphs stand upright, 7 px wide in a 16 px square: boxed
      -- to their own width, so the chip isn't wider on both sides than the rest.
      battery_glyph(p, icon, low, side),
      not side and show.battery_percent and battery_style ~= "pill" and label(p .. "%") or nil,
      details and label(details, { color = on_variant, enter = { opacity = 0 } }) or nil,
    }, side)
  end
end

-- What's playing: the island's compact form as a pill of its own, in its
-- cover's colours, washed from the left as the track goes; on a side, play
-- or pause. The cover plays and pauses; elsewhere a click opens the
-- dashboard, a right-click skips, scrolling steps.
if media_mode == "bar" then player.showing("bar", true) end

function modules.media(side)
  return function()
    if media_mode ~= "bar" or not media.present or not media.title then return nil end
    local click = module_click("media")
    local scroll = scrolls("media") and function(steps) if steps > 0 then media.next() else media.previous() end end or nil
    if side then
      return chip({
        id = "media", on_click = function(button)
          if button == "left" then hide_panels("dashboard") media.play_pause() else click(button) end
        end,
        on_scroll = scroll,
        Icon { media.playing and icons.pause or icons.play, size = icon_size, fill = 1, color = primary },
      }, true)
    end
    return Box {
      id = "media", cursor = "pointer",
      on_hover = card_hover("media"),
      cards.media(),
      enter = { opacity = 0, scale = 0.9 }, exit = { opacity = 0, scale = 0.9 },
      pressed = { scale = 0.97 },
      animate = { opacity = soft, scale = quick },
      on_click = click,
      on_scroll = scroll,
      player.compact { id = "media-pill", height = math.max(26, math.min(thickness - 4, 32)), width = 200,
                       pill = true, fill = true, cover_click = true },
    }
  end
end
-- The focused window's title, moving along when it's long; not on a side.
function modules.title(side)
  return function()
    local w = compositor.window()
    if side or not w or (w.title or "") == "" then return nil end
    -- Its own pill (it's bare: with no window there's no capsule).
    return chip {
      id = "title", enter = { opacity = 0 }, exit = { opacity = 0 },
      background = look.background == "none" and callia.alpha(container, 0.85) or container,
      Text { w.title, font = font .. ":medium", size = 13, color = on_surface, max_width = 320,
             marquee = not style.reduced_motion or nil, wrap = style.reduced_motion or nil,
             max_lines = style.reduced_motion and 1 or nil },
    }
  end
end

-- The keyboard layout, from livia.conf's [input] layout (the first of a
-- list); a layout switched to says so in the island.
local function config_home()
  local v = os.getenv("XDG_CONFIG_HOME")
  return (v and v:sub(1, 1) == "/") and v or ((os.getenv("HOME") or "") .. "/.config")
end
local livia_conf = files.read(config_home() .. "/livia/livia.conf")
function modules.keyboard(side)
  return function()
    local layout = (livia_conf.value or ""):match("\n%s*layout%s*=%s*([%w_,%-]+)") or "us"
    layout = layout:match("^[^,]+"):upper()
    return chip({ id = "keyboard", Icon { "keyboard", size = icon_size, color = on_variant },
                  not side and label(layout) or nil }, side)
  end
end

-- The processor's and memory's use, as two small rings, from /proc every
-- 2 s while the module is on the bar.
local usage = state({ cpu = 0, mem = 0, rx = 0, tx = 0 })
local last_cpu, last_net
local function sample()
  local now = {}
  local f = io.open("/proc/stat")
  if f then
    local line = f:read("l") or ""
    f:close()
    local n, total, idle = 0, 0, 0
    for v in line:gmatch("%d+") do
      n = n + 1
      total = total + tonumber(v)
      if n == 4 or n == 5 then idle = idle + tonumber(v) end
    end
    if last_cpu and total > last_cpu[1] then now.cpu = 1 - (idle - last_cpu[2]) / (total - last_cpu[1]) end
    last_cpu = { total, idle }
  end
  f = io.open("/proc/meminfo")
  if f then
    local text = f:read("a") or ""
    f:close()
    local total = tonumber(text:match("MemTotal:%s*(%d+)")) or 1
    local avail = tonumber(text:match("MemAvailable:%s*(%d+)")) or total
    now.mem = 1 - avail / total
  end
  f = io.open("/proc/net/dev")
  if f then
    local rx, tx = 0, 0
    for line in f:lines() do
      local name, r, t = line:match("^%s*([^:%s]+):%s*(%d+)%s+%d+%s+%d+%s+%d+%s+%d+%s+%d+%s+%d+%s+%d+%s+(%d+)")
      if name and name ~= "lo" then rx, tx = rx + tonumber(r), tx + tonumber(t) end
    end
    f:close()
    -- A sample every 2 s.
    if last_net then now.rx, now.tx = math.max(0, rx - last_net[1]) / 2, math.max(0, tx - last_net[2]) / 2 end
    last_net = { rx, tx }
  end
  local before = usage.value
  usage.value = { cpu = now.cpu or before.cpu, mem = now.mem or before.mem, rx = now.rx or before.rx, tx = now.tx or before.tx }
end
-- Whether the bar has a module, in any section.
local function on_bar(name)
  for _, capsules in pairs(sections) do
    for _, capsule in ipairs(capsules) do
      for _, m in ipairs(capsule) do if m == name then return true end end
    end
  end
  return false
end
if on_bar("resources") or on_bar("netspeed") then
  callia.every(2, sample)
  sample()
end
local function sampled() return usage.value end

local function ring(id, value, icon)
  return Box { id = id, width = icon_size + 6, height = icon_size + 6, justify = "center", align = "center",
    Arc { width = icon_size + 6, height = icon_size + 6, from = 0, to = math.max(0.01, value), thickness = 2.5,
          color = value > 0.85 and danger or primary, track = callia.alpha(on_surface, 0.16),
          animate = { to = style.slide } },
    Icon { icon, size = icon_size - 6, fill = 1, color = on_surface } }
end

function modules.resources(side)
  return function()
    local u = sampled()
    return chip({ id = "resources", gap = 6,
                  ring("resources:cpu", u.cpu, "memory"),
                  not side and label(math.floor(u.cpu * 100 + 0.5) .. "%") or nil,
                  ring("resources:mem", u.mem, "memory_alt"),
                  not side and label(math.floor(u.mem * 100 + 0.5) .. "%") or nil }, side)
  end
end

local function rate(bytes)
  if bytes >= 1e6 then return string.format("%.1f MB/s", bytes / 1e6) end
  if bytes >= 1e3 then return string.format("%.0f kB/s", bytes / 1e3) end
  return string.format("%.0f B/s", bytes)
end

function modules.netspeed(side)
  return function()
    local u = sampled()
    if side then return chip({ id = "netspeed", Icon { "swap_vert", size = icon_size, color = on_surface } }, true) end
    return chip { id = "netspeed", gap = 4,
                  Icon { "arrow_downward", size = icon_size - 2, color = primary }, label(rate(u.rx)),
                  Icon { "arrow_upward", size = icon_size - 2, color = on_variant }, label(rate(u.tx), { color = on_variant }) }
  end
end

-- The weather from wttr.in every half hour: [bar] weather_place (a city;
-- empty for where the connection seems to be). Only asked while the module
-- is on the bar.
local weather = on_bar("weather")
  and exec.poll("curl -s -m 10 'https://wttr.in/" .. conf.get("bar", "weather_place", ""):gsub("[^%w%-%.,]", "+")
                .. "?format=%C|%t'", 1800) or nil
local weather_icons = {
  { "thunder", "thunderstorm" }, { "snow", "weather_snowy" }, { "sleet", "weather_mix" }, { "rain", "rainy" },
  { "drizzle", "rainy" }, { "shower", "rainy" }, { "fog", "foggy" }, { "mist", "foggy" }, { "overcast", "cloud" },
  { "cloud", "partly_cloudy_day" }, { "sun", "sunny" }, { "clear", "clear_day" },
}
function modules.weather(side)
  return function()
    if not weather then return nil end
    local condition, temp = (weather.value or ""):match("^([^|<]+)|%s*([%+%-]?%d+°%a)")
    if not condition then return nil end
    local icon = "partly_cloudy_day"
    for _, w in ipairs(weather_icons) do if condition:lower():find(w[1]) then icon = w[2] break end end
    return chip({ id = "weather", Icon { icon, size = icon_size, fill = 1, color = on_surface },
                  not side and label(temp:gsub("^%+", "")) or nil }, side)
  end
end

-- Power: a menu of lock, log out, suspend, restart and shut down; the last
-- three ask for a second click.
local power_open = state(false)
local power_armed = state(nil)
local function power_item(key, text, icon, command, careful)
  local armed = power_armed.value == key
  return { armed and ("Click again to " .. text:lower()) or text, icon, function()
    if careful and not armed then
      power_armed.value = key
      callia.after(3, function() if power_armed.value == key then power_armed.value = nil end end)
      power_open.value = true
      return
    end
    power_armed.value = nil
    exec.run(command)
  end, danger = careful and armed }
end
function modules.power(side)
  return function()
    return chip({
      id = "power", on_click = closing(function() power_open.value = not power_open.value end),
      Icon { "power_settings_new", size = icon_size, fill = 1, color = on_surface },
      ui.menu { open = power_open, place = card_place[edge()] or "below", width = 220,
        power_item("lock", "Lock", "lock", "loginctl lock-session"),
        power_item("logout", "Log out", "logout", "loginctl terminate-session \"$XDG_SESSION_ID\"", true),
        "-",
        power_item("suspend", "Suspend", "bedtime", "systemctl suspend"),
        power_item("reboot", "Restart", "restart_alt", "systemctl reboot", true),
        power_item("poweroff", "Shut down", "power_settings_new", "systemctl poweroff", true),
      },
    }, side)
  end
end

-- Modules that draw their own pill when they're alone.
local bare = { media = true, title = true }

-- Edit mode (Super+E's Bar, the bar's menu, `callia msg bar edit`): each
-- module shows a handle; dragged, it follows the pointer, a mark shows where
-- it would go, a capsule it would join lights up, and off the bar it would
-- go. A click picks it for the side sheet (barsheet.lua), which adds modules
-- and holds the picked one's options. The grip at the start drags the
-- whole bar to another edge. Kept across the runs callia.conf's changes start.
local editing = callia.keep("editing", false)
local picked = callia.keep("picked", "")
local dragging = state(nil) -- { module, offset_x, offset_y, start_x, start_y, x, y }: x, y on the output.
local drop = state(nil)     -- { section, index, into } or { remove = true } or { edge = ... }.
local editing_at = "top"    -- The edge the bar was last built on.

local function set_editing(on)
  editing.value = on
  dragging.value, drop.value = nil, nil
  if on then
    hide_panels()
    callia.send("barsheet", "show", picked.value)
    callia.send("dock", "edit")
  else
    picked.value = ""
    callia.send("barsheet", "hide")
    callia.send("dock", "done")
  end
end

callia.on_message(function(what, arg)
  if what == "edit" then set_editing(true)
  elseif what == "done" then set_editing(false)
  elseif what == "toggle" then set_editing(not editing.value)
  elseif what == "pick" then picked.value = arg or ""
  end
end)

local function save(new_sections)
  conf.set(conf.path, "bar", layout.lines(new_sections))
end

-- Where along the bar a point is, and how far from its edge.
local function along(at, x, y) return (at == "left" or at == "right") and y or x end
local function away(at, x, y, b)
  if not b then return 0 end
  if at == "top" then return y elseif at == "bottom" then return b.output_height - y
  elseif at == "left" then return x else return b.output_width - x end
end

local function capsule_id(names) return "capsule:" .. table.concat(names, "+") end
local function middle(b, at)
  if at == "left" or at == "right" then return b.y + b.height / 2, b.y, b.y + b.height end
  return b.x + b.width / 2, b.x, b.x + b.width
end

-- Where the dragged module would go, from the pointer on the output.
local function drop_at(module, at, x, y)
  local own_section, own = layout.find(sections, module)
  local sole = own_section and #sections[own_section][own] == 1
  local start_b = callia.bounds("section:start")
  if away(at, x, y, start_b) > thickness + look.gap + 48 then return { remove = true } end
  local p = along(at, x, y)
  -- Onto a capsule's middle: into it.
  for _, name in ipairs(layout.section_names) do
    for i, names in ipairs(sections[name]) do
      if not (name == own_section and i == own) then
        local b = callia.bounds(capsule_id(names))
        if b then
          local mid, lo, hi = middle(b, at)
          local reach = (hi - lo) * 0.3
          if p >= mid - reach and p <= mid + reach then
            local index = i - ((sole and name == own_section and own < i) and 1 or 0)
            return { section = name, index = index, into = true, rendered = i }
          end
        end
      end
    end
  end
  -- Between capsules: the section by the centre's span, the place by the
  -- capsules' middles.
  local c = callia.bounds("section:centre")
  local target = "centre"
  if c then
    local mid, lo, hi = middle(c, at)
    lo, hi = math.min(lo, mid - 40) - 24, math.max(hi, mid + 40) + 24
    target = p < lo and "start" or p > hi and "end" or "centre"
  end
  local rendered, index = 1, 1
  for i, names in ipairs(sections[target]) do
    local b = callia.bounds(capsule_id(names))
    if b and p > (middle(b, at)) then
      rendered = i + 1
      if not (sole and target == own_section and i == own) then index = index + 1 end
    end
  end
  return { section = target, index = index, rendered = rendered }
end

-- The nearest edge to a point on the output.
local function nearest_edge(x, y)
  local b = callia.bounds("section:start")
  if not b then return nil end
  local w, h = b.output_width, b.output_height
  local d = { top = y, bottom = h - y, left = x, right = w - x }
  local best
  for _, e in ipairs(layout.edges) do if not best or d[e] < d[best] then best = e end end
  return best
end

local function drag_module(name, at)
  return function(fx, fy, phase, sx, sy)
    if phase == "start" then
      local b = callia.bounds("edit:" .. name)
      if not b then return end
      local x, y = b.x + fx * b.width, b.y + fy * b.height
      dragging.value = { module = name, offset_x = x - sx, offset_y = y - sy, start_x = x, start_y = y, x = x, y = y }
      return
    end
    local d = dragging.value
    if not d or d.module ~= name then return end
    local x, y = sx + d.offset_x, sy + d.offset_y
    local moved = math.abs(x - d.start_x) + math.abs(y - d.start_y) > 4
    if phase == "move" then
      dragging.value = { module = name, offset_x = d.offset_x, offset_y = d.offset_y,
                         start_x = d.start_x, start_y = d.start_y, x = x, y = y, moved = d.moved or moved }
      drop.value = (d.moved or moved) and drop_at(name, at, x, y) or nil
      return
    end
    -- The end: a click picks it; a drag puts it where the mark is.
    local target = drop.value
    dragging.value, drop.value = nil, nil
    if not (d.moved or moved) then
      picked.value = picked.value == name and "" or name
      callia.send("barsheet", "pick", picked.value)
    elseif target and target.remove then
      save(layout.remove(sections, name))
    elseif target and target.section then
      save(layout.place(sections, name, target.section, target.index, target.into))
    end
  end
end

-- The grip: the whole bar to the nearest edge.
local function drag_bar(fx, fy, phase, sx, sy)
  if phase == "start" then
    local b = callia.bounds("edit:grip")
    if not b then return end
    local x, y = b.x + fx * b.width, b.y + fy * b.height
    dragging.value = { module = "", offset_x = x - sx, offset_y = y - sy, start_x = x, start_y = y, x = x, y = y }
    return
  end
  local d = dragging.value
  if not d or d.module ~= "" then return end
  local x, y = sx + d.offset_x, sy + d.offset_y
  if phase == "move" then
    drop.value = { edge = nearest_edge(x, y) }
    return
  end
  local target = drop.value
  dragging.value, drop.value = nil, nil
  if target and target.edge and target.edge ~= look.edge then conf.set(conf.path, "bar", "edge", target.edge) end
end

-- A module in edit mode: tinted, under a handle that takes the pointer.
local function editable(name, widget, side)
  local d = dragging.value
  local me = d and d.module == name
  local gone = me and drop.value and drop.value.remove
  return Box {
    id = "edit:" .. name, radius = style.round(13),
    background = callia.alpha(primary, (me or picked.value == name) and 0.35 or 0.14),
    translate_x = me and (d.x - d.start_x) or 0, translate_y = me and (d.y - d.start_y) or 0,
    opacity = gone and 0.4 or 1, scale = me and 1.08 or 1,
    animate = not me and { translate_x = style.slide, translate_y = style.slide, scale = quick, background = soft }
      or { scale = quick, opacity = soft },
    widget,
    Box { self = "stretch", cursor = "grab", on_drag = drag_module(name, editing_at) },
    -- Its remove badge, at the top right, over the handle.
    not me and Column { self = "stretch", justify = "start", align = "end",
      Box { id = "edit:remove:" .. name, width = 16, height = 16, radius = style.round(8), cursor = "pointer",
            translate_x = 4, translate_y = -2, justify = "center", align = "center",
            background = style.inverse,
            hovered = { background = danger }, pressed = { scale = 0.9 },
            animate = { background = soft, scale = quick },
            enter = { scale = 0 },
            on_click = function()
              if picked.value == name then picked.value = "" callia.send("barsheet", "pick", "") end
              save(layout.remove(sections, name))
            end,
            Icon { "close", size = 11, weight = 700, color = style.on_inverse } } } or nil,
  }
end

-- Where the mark goes in a section: a short bar across, in the primary colour.
local function mark(side)
  return Box { id = "edit:mark", width = side and 22 or 4, height = side and 4 or 22, radius = 2, background = primary,
               enter = { opacity = 0, scale = 0.5 }, animate = { opacity = soft, scale = quick } }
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
  items[#items + 1] = { editing.value and "Done arranging" or "Arrange the bar", icon = editing.value and icons.check or icons.edit,
                        on_click = function() set_editing(not editing.value) end }
  items[#items + 1] = { "Settings", icon = icons.settings, on_click = function() apps.run("env CALLIA_SETTINGS_PAGE=bar callia app settings") end }
  return ui.menu(items)()
end

-- A click on the bar between the chips closes the panels; a right-click opens the menu.
local function bar_click(button)
  hide_panels()
  if button == "right" then menu_open.value = true end
end

-- The bar's surface: frosted glass over the wallpaper, solid, or none
-- ([bar] background), with its shadow. Latched, it's solid: its fillets
-- are its colour.
local latch = look.style == "latch"
-- A theme other than the surface fills it, glass or not.
local themed = look.theme ~= "surface"
local fill = look.background == "none" and clear
  or (look.background == "glass" and style.glass_on("bar") and not latch and not themed) and clear or colors.fill
local frost = look.background == "glass" and style.glass_on("bar") and not latch and not themed and style.frost(look.radius) or nil
local function surface_box(t, at)
  local slide = at == "top" and { translate_y = -(thickness + look.gap) }
    or at == "bottom" and { translate_y = thickness + look.gap }
    or at == "left" and { translate_x = -(thickness + look.gap) } or { translate_x = thickness + look.gap }
  slide.opacity = 0
  t.radius = t.radius or (latch and 0 or style.round(look.radius))
  t.background = fill
  t.shadow = not latch and look.background ~= "none" and style.shadow or nil
  t.enter = slide
  t.animate = { translate_x = style.slide, translate_y = style.slide, opacity = soft, radius = style.slide }
  if frost then table.insert(t, 1, frost) end
  return Box(t)
end

-- A capsule: its modules side by side, as a pill on the bar (floating,
-- latch) or as a surface of its own (island).
local function capsule(names, side, at, index, section_of)
  local id = capsule_id(names)
  local children = {}
  for _, name in ipairs(names) do
    local make = modules[name]
    if make then
      local widget = make(side)
      if editing.value then
        -- A module with nothing to show still gets its handle while editing.
        widget = editable(name, Box { min_width = 22, min_height = 22, justify = "center", align = "center", widget },
                          side)
      end
      children[#children + 1] = widget
    end
  end
  if #children == 0 then return nil end
  local alone_bare = #names == 1 and bare[names[1]]
  local Line = side and Column or Row
  if look.style == "island" and not alone_bare then
    return surface_box({
      id = id, align = "center", justify = "center",
      width = side and thickness or nil, height = not side and thickness or nil,
      on_hover = leave_capsule, on_click = bar_click, cursor = "default",
      Line { align = "center", padding = side and { 4, 0 } or { 0, 4 }, table.unpack(children) },
    }, at)
  end
  if alone_bare then return Line { id = id, table.unpack(children) } end
  local joining = drop.value and drop.value.into and drop.value.section == section_of
    and drop.value.rendered == index
  return Line {
    id = id, align = "center",
    width = side and 30 or nil, height = not side and 30 or nil,
    radius = style.round(15), padding = side and { 2, 0 } or { 0, 2 }, gap = 0,
    background = joining and callia.alpha(primary, 0.4)
      or look.background == "none" and callia.alpha(container, 0.85) or container,
    animate = { background = soft },
    on_hover = leave_capsule,
    table.unpack(children),
  }
end

local function section(name, side, at)
  local list = {}
  local d = drop.value
  for i, names in ipairs(sections[name]) do
    if d and d.section == name and not d.into and d.rendered == i then list[#list + 1] = mark(side) end
    local c = capsule(names, side, at, i, name)
    if c then list[#list + 1] = c end
  end
  if d and d.section == name and not d.into and d.rendered > #sections[name] then list[#list + 1] = mark(side) end
  -- An empty section, while editing, still has room to drop into.
  if editing.value and #list == 0 then list[1] = Box { width = side and 22 or 40, height = side and 40 or 22 } end
  return list
end

-- The bar on one edge: start, end and the centre, centred on the bar
-- whatever the sides hold.
local function bar(at)
  local side = at == "left" or at == "right"
  local Line = side and Column or Row
  local gap = look.style == "island" and look.gap or look.spacing
  local function part(name, extra)
    local t = { id = "section:" .. name, gap = gap, align = "center" }
    for k, v in pairs(extra or {}) do t[k] = v end
    for _, c in ipairs(section(name, side, at)) do t[#t + 1] = c end
    return Line(t)
  end
  editing_at = at
  local rows = {
    self = "stretch", gap = gap, align = "center",
    part("start"), Spacer {}, part("end"),
  }
  if editing.value then
    local target = drop.value and drop.value.edge
    table.insert(rows, 1, Box {
      id = "edit:grip", radius = style.round(13), background = style.primary_container,
      padding = side and { 6, 0 } or { 0, 8 }, height = not side and 26 or nil, width = side and 26 or nil,
      justify = "center", align = "center", cursor = "grab", on_drag = drag_bar,
      (side and Column or Row) { gap = 4, align = "center",
        Icon { icons.grip, size = icon_size, color = style.on_primary_container },
        not side and target and target ~= at and label(target:sub(1, 1):upper() .. target:sub(2),
                                                        { color = style.on_primary_container }) or nil },
    })
  end
  local centre = part("centre", { self = "center" })
  if look.style == "island" then
    -- Capsules with the wallpaper between them.
    return Box {
      self = "stretch", on_click = bar_click, cursor = "default",
      Line(rows), centre, bar_menu,
    }
  end
  rows.padding = side and { 4, 0 } or { 0, 4 }
  local body = surface_box({
    id = "bar", self = "stretch", on_click = bar_click, cursor = "default",
    width = side and thickness or nil, height = not side and thickness or nil,
    Box { self = "stretch", Line(rows), centre },
    bar_menu,
  }, at)
  if not latch then return body end
  -- Latched: the bar, then its fillets along its inner edge.
  local r = look.fillet
  local fillets = (side and Column or Row) {
    self = "stretch",
    style.fillet(at, "start", r, fill), Spacer {}, style.fillet(at, "end", r, fill),
  }
  local Across = side and Row or Column
  if at == "top" or at == "left" then return Across { self = "stretch", body, fillets } end
  return Across { self = "stretch", fillets, body }
end

-- The surface: the bar's thickness, its gap from the edge on the outside
-- and room for its shadow on the inside; latched, room for the fillets.
local function size()
  if latch then return thickness + look.fillet end
  return thickness + 2 * look.gap
end
local function reserved()
  if latch then return thickness end
  return thickness + look.gap + 2
end
local function padding(at)
  if latch then return { 0, 0, 0, 0 } end
  local g, e = look.gap, look.gap + 2 -- {top, right, bottom, left}
  if at == "top" or at == "bottom" then return { g, e, g, e } end
  return { e, g, e, g }
end

return Layer {
  anchor = edge,
  namespace = "callia-bar",
  input = latch and "shape" or true,
  height = function() local at = edge() return (at == "top" or at == "bottom") and size() or nil end,
  width = function() local at = edge() return (at == "left" or at == "right") and size() or nil end,
  exclusive = reserved(),
  padding = function() return padding(edge()) end,
  function() return bar(edge()) end,
}
