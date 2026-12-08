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
-- scroll to step through. The status icons all work alike: click for the
-- dashboard (the bell for the notifications), right-click for the quick
-- switch (do not disturb, Bluetooth, Wi-Fi, mute); scroll the volume to
-- change it. Hover them for more. Right-click the bar itself for its menu:
-- the wallpaper, do not disturb, Settings.

-- callia.conf's [bar] (Settings sets them):
local conf = require "conf"
local ui = require "ui"
local player = require "player"
local layout = require "barlayout"
local look = layout.look()                                         -- Style, edge, sizes: lib/barlayout.lua.
local sections = layout.sections()                                 -- What's where.
local thickness = look.thickness                                   -- The bar's own height (its width on a side).
local workspace_numbers = conf.get("bar", "workspace_numbers", false) -- Each workspace's number in its dot, or plain dots.
local workspaces_shown = math.max(1, conf.get("bar", "workspaces_shown", 5)) -- At least these, the rest once used.
local show = {
  volume_percent = conf.get("bar", "volume_percent", true),
  battery_percent = conf.get("bar", "battery_percent", true),
  date = conf.get("bar", "date", false),                            -- Always beside the time.
}
local media_mode = conf.get("bar", "media", "island")             -- What's playing: "island" (island.lua), "bar" or "off".
local twelve = conf.get("bar", "hours", 24) == 12
local time_format = (twelve and "%-I:%M" or "%H:%M")
  .. (conf.get("bar", "seconds", false) and ":%S" or "")
  .. (twelve and " %p" or "")

local font = style.font
local icon_size = look.icon_size

-- Colours, as Material 3 builds them from a few roles.
local tone = style.tone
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
  play = "play_arrow", pause = "pause",
  wallpaper = "wallpaper", settings = "settings", edit = "edit",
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
-- anywhere on its capsule; they all close when it leaves. Labels closing as
-- the pointer crossed chips would slide the chips under it.
local function hover(name) return function(inside) if inside then hovering[name].value = true end end end
local function leave_capsule(inside)
  if inside then return end
  for _, s in pairs(hovering) do s.value = false end
end
local show_date = callia.keep("show_date", false)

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

function modules.workspaces(side)
  return (side and Column or Row) {
    id = "workspaces",
    align = "center",
    padding = side and { 4, 0 } or { 0, 4 },
    on_scroll = function(steps) step_workspace(steps) end,
    function() return workspace_dots(side) end,
  }
end

-- The clock in Google Sans Flex's narrow, rounded digits; its digits roll
-- as they change. Click for the date. On a side, the hours over the minutes.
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
      on_click = closing(function() show_date.value = not show_date.value end),
      part("clock:hours", twelve and "%-I" or "%H"),
      part("clock:minutes", "%M"),
    }, true)
  end
  return chip {
    id = "clock",
    -- Even on both sides, so its hover highlight sits centred on the time.
    padding = { 0, 12 },
    gap = 8,
    on_click = closing(function() show_date.value = not show_date.value end),
    function()
      return ui.roll { clock.format(time_format), id = "clock:time", font = font, size = 16, weight = 750, stretch = 62,
                       round = 100, color = on_surface }
    end,
    function()
      if not (show_date.value or show.date) then return nil end
      return label(clock.format("%A, %-d %B"), { color = on_variant, enter = { opacity = 0 } })
    end,
  }
end

function modules.bell(side)
  return function()
    if not notifications.present then return nil end
    local unread = notifications.unread
    return chip({
      id = "notifications",
      on_click = closing(function(button)
        if button == "left" then callia.send("history", "toggle", ui.from("notifications")) else notifications.toggle_dnd() end
      end, "history"),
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
      on_click = closing(function(button)
        if button == "right" then bluetooth.set_powered(not bluetooth.powered) else dashboard("bluetooth") end
      end, "dashboard"),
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
      on_hover = hover("network"),
      on_click = closing(function(button)
        if button == "right" then network.set_wifi(not network.wifi.enabled) else dashboard("network") end
      end, "dashboard"),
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
      -- Muting with the dashboard open leaves it open, to show it.
      on_click = closing(function(button)
        if button == "right" then audio.toggle_muted() else dashboard("volume") end
      end, "dashboard"),
      on_scroll = function(steps) audio.change_volume(-steps * 0.05) end,
      -- Muted: the crossed speaker, dimmed like the other off states.
      Icon { icon, size = icon_size, fill = 1, color = out.muted and on_variant or on_surface },
      not side and show.volume_percent and label(percent .. "%", { color = out.muted and on_variant or on_surface }) or nil,
    }, side)
  end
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
      on_hover = hover("battery"),
      on_click = closing(function(button) if button ~= "right" then dashboard("battery") end end, "dashboard"),
      background = low and callia.alpha(danger, 0.2) or nil,
      -- The battery glyphs stand upright, 7 px wide in a 16 px square: boxed
      -- to their own width, so the chip isn't wider on both sides than the rest.
      Box {
        width = math.ceil(icon_size * 9 / 16), height = icon_size, justify = "center", align = "center",
        Icon { icon, size = icon_size, fill = 1, color = low and danger or battery.charging and primary or on_surface },
      },
      not side and show.battery_percent and label(p .. "%") or nil,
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
    local function click(button)
      if button == "right" then media.next() else dashboard("media") end
    end
    local function scroll(steps) if steps > 0 then media.next() else media.previous() end end
    if side then
      return chip({
        id = "media", on_click = closing(function(button)
          if button == "left" then media.play_pause() else click(button) end
        end, "dashboard"),
        on_scroll = scroll,
        Icon { media.playing and icons.pause or icons.play, size = icon_size, fill = 1, color = primary },
      }, true)
    end
    return Box {
      id = "media", cursor = "pointer",
      enter = { opacity = 0, scale = 0.9 }, exit = { opacity = 0, scale = 0.9 },
      pressed = { scale = 0.97 },
      animate = { opacity = soft, scale = quick },
      on_click = closing(click, "dashboard"),
      on_scroll = scroll,
      player.compact { id = "media-pill", height = math.max(26, math.min(thickness - 4, 32)), width = 200,
                       pill = true, fill = true, cover_click = true },
    }
  end
end
-- Modules that draw their own pill when they're alone.
local bare = { media = true }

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
local fill = look.background == "none" and clear
  or (look.background == "glass" and not latch) and clear or style.surface
local frost = look.background == "glass" and not latch and style.frost(look.radius) or nil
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
local function capsule(names, side, at, index)
  local id = "capsule:" .. table.concat(names, "+")
  local children = {}
  for _, name in ipairs(names) do
    local make = modules[name]
    if make then children[#children + 1] = make(side) end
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
  return Line {
    id = id, align = "center",
    width = side and 30 or nil, height = not side and 30 or nil,
    radius = style.round(15), padding = side and { 2, 0 } or { 0, 2 }, gap = 0,
    background = look.background == "none" and callia.alpha(container, 0.85) or container,
    on_hover = leave_capsule,
    table.unpack(children),
  }
end

local function section(name, side, at)
  local list = {}
  for i, names in ipairs(sections[name]) do
    local c = capsule(names, side, at, i)
    if c then list[#list + 1] = c end
  end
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
  local rows = {
    self = "stretch", gap = gap, align = "center",
    part("start"), Spacer {}, part("end"),
  }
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
