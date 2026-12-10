-- The Bluetooth panel: drops from the bar's Bluetooth chip (click it, or
-- `callia msg bluetooth toggle`). The switch turns the adapter on and off.
--
--   My devices   click one to open it: Connect or Disconnect, and Forget
--   Nearby       found while the panel is open (a search lasts a minute;
--                Search starts another); click one to pair, trust and
--                connect it
--
-- When a device asks to confirm a code, for a PIN, or to use a service,
-- the question shows at the top, and the panel opens for it if it's
-- closed. A click outside closes the panel; once it has been clicked it
-- takes keys, and Escape closes it.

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
  bluetooth = "bluetooth", connected = "bluetooth_connected", off = "bluetooth_disabled",
  headset = "headset_mic", headphones = "headphones", speaker = "speaker", keyboard = "keyboard",
  mouse = "mouse", gamepad = "sports_esports", phone = "smartphone", computer = "computer",
  display = "monitor", watch = "watch", down = "expand_more", search = "search",
  forget = "delete", key = "key", shield = "shield",
}

-- BlueZ's icon names (freedesktop's) to the glyphs.
local kinds = {
  ["audio-headset"] = icons.headset, ["audio-headphones"] = icons.headphones,
  ["audio-card"] = icons.speaker, ["input-keyboard"] = icons.keyboard, ["input-mouse"] = icons.mouse,
  ["input-tablet"] = icons.mouse, ["input-gaming"] = icons.gamepad, phone = icons.phone,
  computer = icons.computer, ["video-display"] = icons.display, ["multimedia-player"] = icons.speaker,
}
local function kind_icon(name) return kinds[name] or icons.bluetooth end

local open = state(false)
callia.on_change(function() return open.value end, function(on) if on then ui.only("bluetooth") end end) -- One open at a time.
local origin = state(nil) -- Where it opened from (ui.origin), to grow out of it and back.
place.follow(function() return origin.value end, function() return width end, "card") -- Under what opened it.
local expanded = state(nil) -- The device opened to its actions.
local message = state(nil)  -- Why the last action was refused.
local answer = state("")    -- What's typed for a PIN or passkey.
local turns = state(0)      -- The search spinner's turns.

local function close()
  open.value = false
  bluetooth.scan(false)
end

local function show()
  open.value, expanded.value, message.value = true, nil, nil
  bluetooth.scan(true)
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

-- A device asking to pair (a phone, a keyboard) opens the panel to ask.
callia.on_change(function() return bluetooth.prompt and bluetooth.prompt.kind end, function(now)
  if now and not open.value then open.value, expanded.value, message.value = true, nil, nil end
end)

-- The spinner turns once a second while a search runs and the panel shows.
callia.every(1, function()
  if open.value and bluetooth.scanning then turns.value = turns.value + 1 end
end)

-- Each action says why when it's refused.
local function act(ok, why) message.value = (not ok) and why or nil end

local function toggle(id)
  if expanded.value == id then expanded.value = nil else expanded.value = id end
end

-- Pieces

local function label(text, size, color, weight)
  return Text { text, font = font .. (weight and (":" .. weight) or ""), size = size or 14, color = color or on_surface }
end

local function clipped(text, w, size, color, weight)
  return Box { width = w, clip = true, align = "start", label(text, size, color, weight) }
end

-- A pill button: filled for the main action, tonal for the rest.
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

-- The on/off switch.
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

local function section(text, extra)
  return Row {
    padding = { 6, 4, 2, 4 }, gap = 8,
    label(text, 12, on_variant, "semibold"),
    Spacer {},
    extra or false,
  }
end

local function empty(text, icon, extra)
  return ui.empty { compact = true, title = text, icon = icon, action = extra }
end

-- The question from the pairing agent.

local function prompt_card(p)
  local title, body, actions
  if p.kind == "confirm" then
    title = "Pair with " .. p.device .. "?"
    body = "Check that it shows this code"
    actions = { button("Cancel", function() act(bluetooth.answer(false)) end),
                button("Pair", function() act(bluetooth.answer(true)) end, true) }
  elseif p.kind == "authorize" then
    title = "Allow " .. p.device .. "?"
    body = p.service and ("It wants to use " .. p.service) or "It wants to pair"
    actions = { button("Deny", function() act(bluetooth.answer(false)) end),
                button("Allow", function() act(bluetooth.answer(true)) end, true) }
  elseif p.kind == "display" then
    title = "Type this on " .. p.device
    body = "Then press Enter on it"
    actions = { button("Cancel", function() act(bluetooth.answer(false)) end) }
  else
    title = p.device .. " asks for a " .. (p.kind == "pin" and "PIN" or "passkey")
    body = p.kind == "pin" and "Often 0000 or 1234, or the one in its manual" or "The number it shows"
    local function submit() act(bluetooth.answer(true, answer.value)) answer.value = "" end
    actions = { button("Cancel", function() act(bluetooth.answer(false)) end),
                button("Send", submit, true) }
    body = Column {
      gap = 8,
      label(body, 12, on_variant),
      Row {
        height = 40, radius = style.round(20), padding = { 0, 14 }, background = surface,
        Input {
          id = "code", grow = 1, size = 15, font = font,
          value = function() return answer.value end,
          placeholder = p.kind == "pin" and "PIN" or "Passkey",
          focus = true,
          on_change = function(text) answer.value = text end,
          on_submit = submit,
        },
      },
    }
  end
  return Column {
    id = "prompt", padding = 16, gap = 10, radius = style.round(22),
    background = callia.alpha(primary, 0.14),
    enter = { opacity = 0, translate_y = -8 },
    Row { gap = 10, Icon { icons.key, size = 18, color = primary }, label(title, 15, on_surface, "bold") },
    type(body) == "string" and label(body, 12, on_variant) or body,
    p.code and Row {
      gap = 6, justify = "center", padding = { 4, 0 },
      (function()
        local digits = {}
        for i = 1, #p.code do
          local typed = p.kind == "display" and i <= (p.entered or 0)
          digits[i] = Box {
            width = 34, height = 42, radius = style.round(10), background = typed and primary or surface,
            label(p.code:sub(i, i), 22, typed and on_primary or on_surface, "bold"),
          }
        end
        return digits
      end)(),
    } or false,
    Row { gap = 8, justify = "end", actions },
  }
end

-- Devices

local function subtitle(d)
  if d.busy then return (d.busy:gsub("^%l", string.upper)) .. "\u{2026}" end
  if d.connected then return d.battery and ("Connected \u{00b7} " .. d.battery .. "%") or "Connected" end
  if d.paired then return "Not connected" end
  return d.address ~= "" and d.address or "Nearby"
end

-- A row's actions, inside its card once it's opened: equal-width buttons
-- with an icon. kind "danger" is tinted with the urgent colour.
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
  local danger = kind == "danger"
  local tint = danger and style.danger or on_surface
  return Row {
    id = id, grow = 1, height = 38, radius = style.round(19), gap = 8, justify = "center",
    background = danger and callia.alpha(style.danger, 0.12) or container_high,
    hovered = { background = danger and callia.alpha(style.danger, 0.2) or callia.mix(container_high, on_surface, 0.07) },
    pressed = style.squeeze(19, 0.97),
    animate = { radius = style.quick, background = soft, scale = quick },
    on_click = click,
    Icon { icon, size = 16, color = tint },
    label(text, 13, tint, "semibold"),
  }
end

-- A device: a row that opens, on a click, into a card with its actions.
local function device_row(d)
  local opened = expanded.value == d.id
  local function connect()
    expanded.value = nil
    if d.connected then act(bluetooth.disconnect(d.id)) else act(bluetooth.connect(d.id)) end
  end
  local function click()
    if d.busy then return end
    if d.paired then toggle(d.id) else act(bluetooth.pair(d.id)) end
  end
  local trailing
  if d.busy then
    trailing = Arc { width = 20, height = 20, from = 0, to = 0.7, thickness = 2.5, color = primary,
                     rotation = turns.value * 360, animate = { rotation = style.spin } }
  elseif d.paired then
    trailing = Icon { icons.down, size = 18, color = on_variant, rotation = opened and 180 or 0,
                      animate = { rotation = quick } }
  else
    trailing = label("Pair", 13, primary, "semibold")
  end
  return Column {
    id = "device" .. d.id,
    radius = style.round(22), clip = true,
    background = opened and container or d.connected and callia.alpha(primary, 0.10) or clear,
    animate = { background = soft, height = style.slide },
    Row {
      padding = { 10, row_pad }, gap = 12,
      hovered = { background = layer_hover }, animate = { background = soft },
      on_click = click,
      Box {
        width = badge, height = badge, radius = style.round(badge / 2),
        background = d.connected and primary or container_high,
        animate = { background = soft },
        Icon { kind_icon(d.icon), size = 20, color = d.connected and on_primary or on_surface },
      },
      Column {
        gap = 2, grow = 1,
        clipped(d.name, text_width, 14, on_surface, "semibold"),
        clipped(subtitle(d), text_width, 12, d.connected and primary or on_variant),
      },
      Box { width = 32, height = 32, trailing },
    },
    opened and Row {
      id = "actions" .. d.id, gap = 8, padding = { 2, row_pad, 10, row_pad },
      enter = { opacity = 0 }, exit = { opacity = 0 },
      action("connect" .. d.id, d.connected and icons.off or icons.connected,
             d.connected and "Disconnect" or "Connect", connect),
      action("forget" .. d.id, icons.forget, confirming.value == "forget" .. d.id and "Forget it?" or "Forget",
             sure("forget" .. d.id, function() expanded.value = nil act(bluetooth.forget(d.id)) end), "danger"),
    } or false,
  }
end

local function lists()
  local mine, nearby = {}, {}
  for _, d in ipairs(bluetooth.devices()) do
    if d.paired then mine[#mine + 1] = device_row(d) else nearby[#nearby + 1] = device_row(d) end
  end
  local searching = bluetooth.scanning
  local spinner = searching and Row {
    gap = 6,
    Arc { width = 14, height = 14, from = 0, to = 0.7, thickness = 2, color = primary,
          rotation = turns.value * 360, animate = { rotation = style.spin } },
    label("Searching", 12, on_variant),
  } or Box {
    id = "search", height = 26, padding = { 0, 10 }, radius = style.round(13), background = container,
    hovered = { background = container_high }, animate = { background = soft },
    on_click = function() act(bluetooth.scan(true)) end,
    Row { gap = 5, Icon { icons.search, size = 13, color = on_variant }, label("Search", 12, on_variant, "semibold") },
  }
  return Scroll {
    id = "lists", max_height = 420, fade = style.edge_fade,
    Column {
      gap = 2,
      #mine > 0 and section("My devices") or false,
      #mine > 0 and List { gap = 2, mine } or false,
      section("Nearby", spinner),
      #nearby > 0 and List { gap = 2, nearby }
        or Box { padding = { 8, 4, 12, 4 }, align = "start",
                 label(searching and "Put the device in pairing mode" or "Nothing found", 13, on_variant) },
    },
  }
end

-- The panel

local function body()
  if not bluetooth.present then return empty("No Bluetooth adapter", icons.off) end
  if not bluetooth.powered then
    return empty("Bluetooth is off", icons.off,
                 button("Turn on", function() act(bluetooth.set_powered(true)) bluetooth.scan(true) end, true))
  end
  return lists()
end

local function header()
  local connected = bluetooth.connected or 0
  return Row {
    gap = 10, padding = { 2, 4, 0, 4 },
    Icon { bluetooth.powered and icons.bluetooth or icons.off, size = 20, color = primary },
    Column {
      gap = 0, grow = 1,
      label("Bluetooth", 17, on_surface, "bold"),
      bluetooth.powered and connected > 0
        and label(connected == 1 and (bluetooth.device or "1 device") or (connected .. " devices"), 12, on_variant)
        or false,
    },
    bluetooth.present and switch(bluetooth.powered, function()
      local on = not bluetooth.powered
      act(bluetooth.set_powered(on))
      if on then bluetooth.scan(true) end
    end) or false,
  }
end

local function footer()
  local text = message.value or bluetooth.notice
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
  namespace = "callia-bluetooth",
  visible = function() return open.value end,
  on_key = function(key)
    if key == "Escape" then close() return true end
    return false
  end,

  -- Anywhere but the card closes it.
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
      on_click = function() end, -- Clicks on the card stay on it.
      -- The content at its own width, so it doesn't reflow as the card grows.
      Column {
        id = "content", width = width - 2 * pad, gap = 12, align = "stretch",
        enter = { opacity = 0 }, exit = { opacity = 0 }, animate = { opacity = style.fade },
        header,
        function() return bluetooth.prompt and prompt_card(bluetooth.prompt) or nil end,
        body,
        footer,
      },
    })),
  },
}
