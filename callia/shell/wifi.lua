-- The Wi-Fi panel: drops from the bar's network chip (click it, or
-- `callia msg wifi toggle`). The switch turns Wi-Fi on and off.
--
-- Click a network to open it: a saved one offers Connect and Forget, the
-- connected one Disconnect and Forget, a new secured one its password
-- (Enter joins); an open new one joins at once. A wrong password asks
-- again. A click outside closes the panel; once it has been
-- clicked it takes keys, and Escape closes it.

local place = require("barlayout").panel()
local ui = require "ui"
local font = style.font
local width = 380       -- The card.
local pad = 16
local inner = width - 2 * pad
local badge = 40
local row_pad = 10
local text_width = inner - 2 * row_pad - badge - 12 - 12 - 32 -- Beside the badge and the arrow.

local tone = style.tone
local surface = style.panel -- Glass with the compositor's blur, when panels have it.
local container = style.container
local container_high = style.container_high
local on_surface = style.on_surface
local on_variant = style.on_variant
local primary = style.primary
local on_primary = style.on_primary
local layer_hover = callia.alpha(style.on_surface, 0.07)
local clear = style.clear

local quick = style.quick
local soft = style.soft

local icons = {
  wifi = { "signal_wifi_0_bar", "network_wifi_1_bar", "network_wifi_2_bar", "network_wifi_3_bar", "signal_wifi_4_bar" },
  wifi_lock = { "signal_wifi_4_bar_lock", "network_wifi_1_bar_locked", "network_wifi_2_bar_locked", "network_wifi_3_bar_locked", "signal_wifi_4_bar_lock" },
  off = "signal_wifi_off", down = "expand_more", lock = "lock", forget = "delete",
  refresh = "refresh", eye = "visibility", eye_off = "visibility_off", enter = "keyboard_return",
}

local open = state(false)
callia.on_change(function() return open.value end, function(on) if on then ui.only("wifi") end end) -- One open at a time.
local origin = state(nil) -- Where it opened from (ui.origin), to grow out of it and back.
place.follow(function() return origin.value end, function() return width end, "card") -- Under what opened it.
local expanded = state(nil) -- The network whose actions or password field show.
local message = state(nil)  -- Why the last action was refused.
local password = state("")
local reveal_password = state(false)
local turns = state(0)

local function close() open.value = false end

local function show()
  open.value, expanded.value, message.value, password.value = true, nil, nil, ""
  network.dismiss()
  network.scan()
end

callia.on_message(function(what, ...)
  if (what == "toggle" and not open.value) or what == "show" then origin.value = ui.origin(...) end
  if what == "toggle" then
    if open.value then close() else show() end
  elseif what == "show" then
    show()
  elseif what == "hide" then
    close()
  end
end)

-- A wrong password opens the field again for that network.
callia.on_change(function()
  local a = network.attempt
  return a and a.needs_password and a.ssid or nil
end, function(ssid)
  if ssid then expanded.value, password.value = ssid, "" end
end)

callia.every(1, function()
  if open.value then turns.value = turns.value + 1 end
end)

local function act(ok, why) message.value = (not ok) and why or nil return ok end

local function toggle(ssid)
  message.value = nil
  password.value, reveal_password.value = "", false
  if expanded.value == ssid then expanded.value = nil else expanded.value = ssid end
end

-- Pieces

local function label(text, size, color, weight)
  return Text { text, font = font .. (weight and (":" .. weight) or ""), size = size or 14, color = color or on_surface }
end

local function clipped(text, w, size, color, weight)
  return Box { width = w, clip = true, align = "start", label(text, size, color, weight) }
end

local function button(text, click, filled, id)
  return Box {
    id = id, height = 32, padding = { 0, 14 }, radius = style.round(16),
    background = filled and primary or container_high,
    hovered = { background = filled and callia.mix(primary, on_surface, 0.12) or callia.mix(container_high, on_surface, 0.06) },
    pressed = style.squeeze(16, 0.95),
    animate = { radius = style.quick, background = soft, scale = quick },
    on_click = click,
    label(text, 13, filled and on_primary or on_surface, "semibold"),
  }
end

local function switch(on, click)
  return Box {
    id = "switch", width = 52, height = 30, radius = style.round(15), cursor = "pointer",
    background = on and primary or container_high,
    border = on and 0 or 2, border_color = callia.alpha(on_surface, 0.3),
    animate = { background = soft },
    on_click = click,
    Box {
      width = on and 22 or 16, height = on and 22 or 16, radius = style.round(11),
      background = on and on_primary or on_variant,
      translate_x = on and 11 or -11,
      animate = { translate_x = quick, width = quick, height = quick, background = soft },
    },
  }
end

local function spinner(size)
  return Arc { width = size, height = size, from = 0, to = 0.7, thickness = size > 16 and 2.5 or 2, color = primary,
               rotation = turns.value * 360, animate = { rotation = style.spin } }
end

local function empty(text, icon, extra)
  return ui.empty { compact = true, title = text, icon = icon, leading = not icon and spinner(28) or nil, action = extra }
end

local function signal_icon(n)
  local level = math.min(5, (n.strength or 0) // 20 + 1)
  return (n.secure and icons.wifi_lock or icons.wifi)[level]
end

local function subtitle(n)
  local a = network.attempt
  if n.connecting then return "Connecting\u{2026}" end
  if a and a.state == "failed" and a.ssid == n.ssid then
    return a.needs_password and "Wrong password?" or "Couldn't connect"
  end
  local parts = {}
  if n.connected then parts[#parts + 1] = "Connected"
  elseif n.saved then parts[#parts + 1] = "Saved" end
  local kinds = { open = "Open", wep = "WEP", wpa = "WPA2", wpa3 = "WPA3", enterprise = "Enterprise" }
  if not n.connected then parts[#parts + 1] = kinds[n.security] end
  if n.band then parts[#parts + 1] = n.band .. " GHz" end
  return table.concat(parts, " \u{00b7} ")
end

-- Joining

local function join(n)
  message.value = nil
  if act(network.connect(n.ssid)) then expanded.value = nil end
end

local function submit(n)
  if act(network.connect(n.ssid, password.value)) then
    expanded.value, password.value = nil, ""
  end
end

-- A row's actions, inside its card once it's opened: equal-width buttons
-- with an icon. kind "danger" is tinted with the urgent colour, "main"
-- with the primary one.
-- Forgetting asks once: the first click turns the button into the
-- question, a second does it; it goes back after a few seconds.
local confirming = state(nil)
local function sure(id, f)
  return function()
    if confirming.value == id then confirming.value = nil f() return end
    confirming.value = id
    callia.after(4, function() if confirming.value == id then confirming.value = nil end end)
  end
end

local function action(id, icon, text, click, kind)
  local tint = kind == "danger" and style.danger or kind == "main" and on_primary or on_surface
  local fill = kind == "danger" and callia.alpha(style.danger, 0.12) or kind == "main" and primary or container_high
  return Row {
    id = id, grow = 1, height = 38, radius = style.round(19), gap = 8, justify = "center",
    background = fill,
    hovered = { background = callia.mix(fill, on_surface, 0.08) },
    pressed = style.squeeze(19, 0.97),
    animate = { radius = style.quick, background = soft, scale = quick },
    on_click = click,
    Icon { icon, size = 16, color = tint },
    label(text, 13, tint, "semibold"),
  }
end

local function password_part(n)
  return Column {
    id = "password" .. n.ssid, gap = 8, padding = { 2, row_pad, 10, row_pad },
    enter = { opacity = 0 }, exit = { opacity = 0 },
    Row {
      height = 40, radius = style.round(20), padding = { 0, 6, 0, 14 }, gap = 6, background = container_high,
      Input {
        id = "field" .. n.ssid, grow = 1, size = 14, font = font,
        value = function() return password.value end,
        placeholder = "Password",
        secret = not reveal_password.value,
        focus = true,
        on_change = function(text) password.value = text end,
        on_submit = function() submit(n) end,
      },
      ui.icon_button { reveal_password.value and icons.eye_off or icons.eye, id = "eye", size = 32,
                       on_click = function() reveal_password.value = not reveal_password.value end },
    },
    Row { action("join" .. n.ssid, icons.enter, "Join", function() submit(n) end, "main") },
  }
end

local function actions_part(n)
  return Row {
    id = "actions" .. n.ssid, gap = 8, padding = { 2, row_pad, 10, row_pad },
    enter = { opacity = 0 }, exit = { opacity = 0 },
    n.connected and action("leave" .. n.ssid, icons.off, "Disconnect",
                           function() expanded.value = nil act(network.disconnect()) end)
      or action("join" .. n.ssid, icons.wifi[5], "Connect", function() join(n) end),
    n.saved and action("forget" .. n.ssid, icons.forget,
                       confirming.value == "forget" .. n.ssid and "Forget it?" or "Forget",
                       sure("forget" .. n.ssid, function() expanded.value = nil act(network.forget(n.ssid)) end),
                       "danger") or false,
  }
end

-- A network: a row that opens, on a click, into a card with its actions,
-- or the password field for a new secured one. An open new one joins.
local function network_row(n)
  local opened = expanded.value == n.ssid
  local asks = not n.saved and n.secure and not n.connected
  local trailing
  if n.connecting then
    trailing = spinner(20)
  elseif n.saved or n.connected or asks then
    trailing = Icon { asks and not opened and icons.lock or icons.down, size = asks and not opened and 15 or 18,
                      color = on_variant, rotation = opened and 180 or 0, animate = { rotation = quick } }
  else
    trailing = label("Join", 13, primary, "semibold")
  end
  local failed = network.attempt and network.attempt.state == "failed" and network.attempt.ssid == n.ssid
  return Column {
    id = "network" .. n.ssid,
    radius = style.round(22), clip = true,
    background = opened and container or n.connected and callia.alpha(primary, 0.10) or clear,
    animate = { background = soft, height = style.slide },
    Row {
      padding = { 10, row_pad }, gap = 12,
      hovered = { background = layer_hover }, animate = { background = soft },
      on_click = function()
        if n.connecting then return end
        if n.saved or n.connected or asks then toggle(n.ssid) else join(n) end
      end,
      Box {
        width = badge, height = badge, radius = style.round(badge / 2),
        background = n.connected and primary or container_high,
        animate = { background = soft },
        Icon { signal_icon(n), size = 20, color = n.connected and on_primary or on_surface },
      },
      Column {
        gap = 2, grow = 1,
        clipped(n.ssid, text_width, 14, on_surface, "semibold"),
        clipped(subtitle(n), text_width, 12, failed and style.danger or n.connected and primary or on_variant),
      },
      Box { width = 32, height = 32, trailing },
    },
    opened and (asks and password_part(n) or actions_part(n)) or false,
  }
end

local function lists()
  local list = network.networks()
  if #list == 0 then return empty("No networks found", icons.wifi[1]) end
  local rows = {}
  for i, n in ipairs(list) do rows[i] = network_row(n) end
  return Scroll { id = "lists", max_height = 440, fade = style.edge_fade, List { gap = 2, rows } }
end

-- The panel

local function body()
  local w = network.wifi
  if not network.present then return empty("NetworkManager isn't running", icons.off) end
  if not w.ready then
    network.networks() -- Asking starts the reading.
    return empty("Looking for networks")
  end
  if not w.present then return empty("No Wi-Fi device", icons.off) end
  if not w.hardware then return empty("Wi-Fi is off by its switch", icons.off) end
  if not w.enabled then
    return empty("Wi-Fi is off", icons.off, button("Turn on", function() act(network.set_wifi(true)) end, true))
  end
  return lists()
end

local function header()
  local w = network.wifi
  local here = network.kind == "wifi" and network.ssid
  return Row {
    gap = 10, padding = { 2, 4, 0, 4 },
    Icon { w.enabled and icons.wifi[5] or icons.off, size = 20, color = primary },
    Column {
      gap = 0, grow = 1,
      label("Wi-Fi", 17, on_surface, "bold"),
      here and label(here, 12, on_variant) or false,
    },
    w.enabled and ui.icon_button { icons.refresh, id = "rescan", size = 36, on_click = function() act(network.scan()) end }
      or false,
    w.present and switch(w.enabled, function() act(network.set_wifi(not w.enabled)) end) or false,
  }
end

local function footer()
  local text = message.value or network.notice
  if not text then return nil end
  return Row {
    id = "notice", padding = { 0, 6 }, enter = { opacity = 0 },
    clipped(text, inner - 12, 12, message.value and style.danger or on_variant),
  }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = 0, -- Below the bar, which stays clickable; the bar closes it.
  output = "focused",
  keyboard = "on_demand", -- Keys go to it once it's clicked; typing elsewhere goes on.
  namespace = "callia-wifi",
  visible = function() return open.value end,
  on_key = function(key)
    if key == "Escape" then
      if expanded.value then expanded.value = nil else close() end
      return true
    end
    return false
  end,

  Column {
    self = "stretch",
    -- Beside the bar, on its edge (lib/barlayout.lua).
    align = place.align, justify = place.justify, padding = place.padding,
    on_click = close,
    cursor = "default",
    Column(ui.motion("panel", {
      origin = function() return origin.value end, corner = place.corner,
      bottom = function() return place.corner().bottom ~= nil end,
    }, {
      id = "card", align = "start", -- While it grows, the content's corner shows.
      width = width, padding = pad, gap = 12, radius = style.round(28),
      background = surface,
      shadow = style.shadow_high,
      clip = true,
      on_click = function() end,
      -- The content at its own width, so it doesn't reflow as the card grows.
      Column {
        id = "content", width = width - 2 * pad, gap = 12, align = "stretch",
        enter = { opacity = 0 }, exit = { opacity = 0 }, animate = { opacity = style.fade },
        header,
        body,
        footer,
      },
    })),
  },
}
