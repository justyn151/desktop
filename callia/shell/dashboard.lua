-- The dashboard: the first stop from the bar's status (click it, or
-- `callia msg dashboard toggle`), in Material 3 Expressive's way.
--
--   the time and date, Wallpaper and Settings
--   quick settings as tiles: Wi-Fi, Bluetooth, sound, the microphone, do not
--     disturb, dark mode. A tile turns its setting on or off; one that's on
--     is filled and its corners tighten. The arrow on Wi-Fi, Bluetooth and
--     sound opens their sheet.
--   volume and brightness sliders
--   what's playing, in its cover's colours: the cover, the track, where it
--     is (drag the line to seek), previous, play or pause, next
--
-- The sheets slide in over it: Wi-Fi's networks, Bluetooth's devices (it
-- searches while the sheet shows), the outputs and microphones. Escape or
-- the arrow goes back; the full panels (and the mixer's apps) are a click
-- away at the sheet's foot. A click outside closes it.

local ui = require "ui"
local conf = require "conf"

local width = 404
local pad = 16
local inner = width - 2 * pad

local quick, soft = style.quick, style.soft

local icons = {
  wifi = { "signal_wifi_0_bar", "network_wifi_1_bar", "network_wifi_2_bar", "network_wifi_3_bar", "signal_wifi_4_bar" },
  wifi_lock = { "signal_wifi_4_bar_lock", "network_wifi_1_bar_locked", "network_wifi_2_bar_locked",
                "network_wifi_3_bar_locked", "signal_wifi_4_bar_lock" },
  wifi_off = "signal_wifi_off", ethernet = "lan",
  bluetooth = "bluetooth", bluetooth_on = "bluetooth_connected", bluetooth_off = "bluetooth_disabled",
  volume = "volume_up", volume_off = "volume_off", mic = "mic", mic_off = "mic_off",
  dnd = "do_not_disturb_on", bell = "notifications", dark = "dark_mode", light = "light_mode",
  brightness = "brightness_6", wallpaper = "wallpaper", settings = "settings",
  back = "arrow_back", forward = "chevron_right", tune = "tune", search = "bluetooth_searching",
  play = "play_arrow", pause = "pause", next = "skip_next", previous = "skip_previous", music = "music_note",
  speaker = "speaker", headphones = "headphones", headset = "headset_mic", hdmi = "settings_input_hdmi",
  bluetooth_audio = "bluetooth_audio", usb = "usb",
  keyboard = "keyboard", mouse = "mouse", gamepad = "sports_esports", phone = "smartphone",
  computer = "computer", display = "monitor",
}

local output_icons = {
  speaker = icons.speaker, headphones = icons.headphones, headset = icons.headset, hdmi = icons.hdmi,
  bluetooth = icons.bluetooth_audio, usb = icons.usb, microphone = icons.mic,
}
local device_icons = {
  ["audio-headset"] = icons.headset, ["audio-headphones"] = icons.headphones, ["audio-card"] = icons.speaker,
  ["input-keyboard"] = icons.keyboard, ["input-mouse"] = icons.mouse, ["input-tablet"] = icons.mouse,
  ["input-gaming"] = icons.gamepad, phone = icons.phone, computer = icons.computer,
  ["video-display"] = icons.display, ["multimedia-player"] = icons.speaker,
}

local open = state(false)
local page = state("main")  -- main, wifi, bluetooth or sound.
local message = state(nil)  -- Why the last action was refused.

local function act(ok, why) message.value = (not ok) and why or nil return ok end

local function go(to)
  message.value = nil
  if page.value == "bluetooth" and to ~= "bluetooth" then bluetooth.scan(false) end
  if to == "wifi" then network.dismiss() network.scan() end
  if to == "bluetooth" and bluetooth.powered then bluetooth.scan(true) end
  page.value = to
end

local function close()
  if page.value == "bluetooth" then bluetooth.scan(false) end
  open.value = false
end

local function show()
  open.value, page.value, message.value = true, "main", nil
end

callia.on_message(function(what, which)
  if what == "toggle" then
    if open.value then close() else show() end
  elseif what == "show" then
    show()
    if which then go(which) end
  elseif what == "hide" then
    close()
  end
end)

-- Another panel taking over: this one goes.
local function hand_to(panel)
  close()
  callia.send(panel, "show")
end

local function mmss(seconds)
  seconds = math.floor(seconds or 0)
  return string.format("%d:%02d", seconds // 60, seconds % 60)
end

-- The header

local function header()
  return Row {
    align = "center", gap = 4, padding = { 0, 4 },
    Column {
      grow = 1, gap = 0,
      Text { clock.format("%H:%M"), font = style.font, size = 34, weight = 700, stretch = 62, round = 100,
             color = style.on_surface },
      ui.text(clock.format("%A, %-d %B"), { size = 13, color = style.on_variant }),
    },
    ui.icon_button { icons.wallpaper, id = "wallpapers", kind = "tonal",
                     on_click = function() hand_to("wallpapers") end },
    ui.icon_button { icons.settings, id = "settings", kind = "tonal",
                     on_click = function() close() apps.run("callia app settings") end },
  }
end

-- Quick settings

-- A tile: the setting's icon, its name and state. Off, a pill on the
-- container; on, filled with the primary colour, its corners tighter. With
-- open_page, an arrow at its end opens that sheet.
local function tile(t)
  local on = t.on
  local background = on and style.primary or style.container_high
  local ink = on and style.on_primary or style.on_surface
  local sub = on and callia.alpha(style.on_primary, 0.8) or style.on_variant
  local h = 64
  return Row {
    id = "tile:" .. t.id, grow = 1, width = 0, height = h, gap = 0, align = "center", clip = true,
    radius = style.round(on and 20 or h / 2), background = background, cursor = "pointer",
    pressed = { scale = 0.97, radius = style.round(14) },
    animate = { background = soft, radius = style.morph, scale = quick },
    Row {
      grow = 1, height = h, gap = 10, padding = { 0, 6, 0, 12 }, align = "center",
      hovered = { background = callia.alpha(ink, 0.08) }, animate = { background = soft },
      on_click = t.on_click,
      Box {
        width = 40, height = 40, justify = "center", align = "center",
        shape = on and "cookie9" or "circle",
        background = on and callia.alpha(style.on_primary, 0.16) or style.secondary_container,
        animate = { shape = style.morph, background = soft },
        Icon { t.icon, size = 20, fill = on and 1 or 0, animate = { fill = soft }, color = on and ink or style.on_secondary_container },
      },
      Column {
        grow = 1, gap = 0,
        ui.text(t.title, { size = 14, weight = "semibold", color = ink, max_width = 108, wrap = true, max_lines = 1 }),
        ui.text(t.subtitle or (on and "On" or "Off"), { size = 12, color = sub, max_width = 108, wrap = true,
                                                         max_lines = 1 }),
      },
    },
    t.open_page and Box {
      id = "more:" .. t.id, width = 40, height = h, justify = "center", align = "center",
      hovered = { background = callia.alpha(ink, 0.08) }, animate = { background = soft },
      on_click = function() go(t.open_page) end,
      Box { width = 1, height = 24, background = callia.alpha(ink, 0.2), translate_x = -20 },
      Icon { icons.forward, size = 20, color = ink },
    } or false,
  }
end

local function wifi_tile()
  local w = network.wifi
  if not network.present then return nil end
  local subtitle
  if not w.enabled then subtitle = "Off"
  elseif network.kind == "wifi" then subtitle = network.ssid or "Connected"
  elseif network.kind == "ethernet" then subtitle = "Ethernet"
  else subtitle = "Not connected" end
  local level = math.min(5, (network.strength or 0) // 20 + 1)
  return tile {
    id = "wifi", title = "Wi-Fi", subtitle = subtitle, on = w.enabled,
    icon = not w.enabled and icons.wifi_off or network.kind == "ethernet" and icons.ethernet or icons.wifi[level],
    on_click = function() act(network.set_wifi(not w.enabled)) end, open_page = "wifi",
  }
end

local function bluetooth_tile()
  if not bluetooth.present then return nil end
  local device = bluetooth.device
  return tile {
    id = "bluetooth", title = "Bluetooth", on = bluetooth.powered,
    subtitle = not bluetooth.powered and "Off" or device or "On",
    icon = not bluetooth.powered and icons.bluetooth_off or device and icons.bluetooth_on or icons.bluetooth,
    on_click = function() act(bluetooth.set_powered(not bluetooth.powered)) end, open_page = "bluetooth",
  }
end

local function sound_tile()
  local out = audio.output
  if not out.present then return nil end
  return tile {
    id = "sound", title = "Sound", on = not out.muted, subtitle = out.muted and "Muted" or out.name,
    icon = out.muted and icons.volume_off or icons.volume,
    on_click = function() audio.toggle_muted() end, open_page = "sound",
  }
end

local function mic_tile()
  local mic = audio.input
  if not mic.present then return nil end
  return tile {
    id = "mic", title = "Microphone", on = not mic.muted, subtitle = mic.muted and "Muted" or "On",
    icon = mic.muted and icons.mic_off or icons.mic,
    on_click = function() audio.toggle_input_muted() end,
  }
end

local function dnd_tile()
  if not notifications.present then return nil end
  return tile {
    id = "dnd", title = "Do not disturb", on = notifications.dnd,
    subtitle = notifications.dnd and "On" or (notifications.unread > 0 and (notifications.unread .. " unread") or "Off"),
    icon = notifications.dnd and icons.dnd or icons.bell,
    on_click = function() notifications.toggle_dnd() end,
  }
end

local function dark_tile()
  return tile {
    id = "dark", title = "Dark mode", on = theme.dark,
    subtitle = conf.get("style", "mode", "dark") == "auto" and "Auto" or nil,
    icon = theme.dark and icons.dark or icons.light,
    on_click = function() conf.set(conf.path, "style", "mode", theme.dark and "light" or "dark") end,
  }
end

-- The tiles two to a row, however many there are.
local function tiles()
  local list = {}
  for _, make in ipairs { wifi_tile, bluetooth_tile, sound_tile, mic_tile, dnd_tile, dark_tile } do
    local t = make()
    if t then list[#list + 1] = t end
  end
  local rows = {}
  for i = 1, #list, 2 do
    rows[#rows + 1] = Row { gap = 8, self = "stretch", list[i], list[i + 1] or Box { grow = 1, width = 0 } }
  end
  return Column { id = "tiles", gap = 8, self = "stretch", rows }
end

-- Sliders

local function sliders()
  local out = audio.output
  return Column {
    id = "sliders", gap = 6, self = "stretch",
    out.present and ui.slider {
      id = "volume", size = "large", width = inner, value = math.min(1, out.volume),
      icon = out.muted and icons.volume_off or icons.volume,
      on_change = function(v) audio.set_volume(v) end,
    } or false,
    brightness.present and ui.slider {
      id = "brightness", size = "large", width = inner, value = brightness.percent / 100,
      icon = icons.brightness,
      on_change = function(v) brightness.set(math.max(1, math.floor(v * 100 + 0.5))) end,
    } or false,
  }
end

-- What's playing

local function media_card()
  if not media.present or not media.title then return nil end
  local scheme = media.seed and callia.scheme(media.seed)
  local background = scheme and scheme.surface_container_high or style.container_high
  local ink = scheme and scheme.on_surface or style.on_surface
  local muted = scheme and scheme.on_surface_variant or style.on_variant
  local accent = scheme and scheme.primary or style.primary
  local on_accent = scheme and scheme.on_primary or style.on_primary
  local track = scheme and scheme.secondary_container or style.secondary_container
  local playing = media.playing
  local length = media.length
  local position = media.position or 0
  local progress = (length and length > 0) and math.min(1, position / length) or 0
  local cover = 76
  local line = inner - 2 * 14
  local function control(id, icon, click, enabled)
    return Box {
      id = id, width = 40, height = 40, radius = style.round(20), justify = "center", align = "center",
      cursor = enabled and "pointer" or nil, opacity = enabled and 1 or 0.38,
      hovered = enabled and { background = callia.alpha(ink, 0.08) } or nil,
      pressed = { scale = 0.9 }, animate = { background = soft, scale = quick },
      on_click = enabled and click or nil,
      Icon { icon, size = 24, fill = 1, color = ink },
    }
  end
  return Column {
    id = "media", self = "stretch", padding = 14, gap = 10, radius = style.round(24), background = background,
    enter = { opacity = 0, scale = 0.96 }, exit = { opacity = 0 },
    animate = { background = soft, opacity = soft, scale = quick },
    Row {
      gap = 14, align = "center",
      media.art and Image { media.art, width = cover, height = cover, radius = style.round(18), fit = "cover" }
        or Box { width = cover, height = cover, radius = style.round(18), justify = "center", align = "center",
                 background = track, Icon { icons.music, size = 34, fill = 1, color = accent } },
      Column {
        grow = 1, gap = 2,
        ui.text(media.title, { size = 15, weight = "semibold", color = ink, max_width = inner - cover - 42,
                               wrap = true, max_lines = 1 }),
        media.artist and ui.text(media.artist, { size = 13, color = muted, max_width = inner - cover - 42,
                                                 wrap = true, max_lines = 1 }) or false,
        media.player and ui.text(media.player, { size = 11, color = accent, weight = "medium" }) or false,
      },
    },
    -- Where it is: drag (or click) to seek.
    Box {
      id = "seek", width = line, height = 18, align = "center", cursor = media.can_seek and "pointer" or nil,
      on_drag = media.can_seek and function(x) media.seek(math.max(0, math.min(1, x)) * length) end or nil,
      Wave {
        width = line, height = 14, progress = progress, thickness = 4, amplitude = playing and 2.5 or 0,
        wavelength = 28, speed = playing and 0.5 or 0, color = accent, track = track,
        animate = { progress = quick, amplitude = style.slide },
      },
    },
    Row {
      align = "center", gap = 4,
      ui.text(mmss(position), { size = 11, color = muted }),
      Spacer {},
      control("previous", icons.previous, function() media.previous() end, media.can_previous),
      -- Play and pause: a filled shape, round while paused, a cookie while it plays.
      Box {
        id = "play", width = 52, height = 52, justify = "center", align = "center", cursor = "pointer",
        shape = playing and "cookie9" or "circle", background = accent,
        hovered = { background = callia.mix(accent, on_accent, 0.1) }, pressed = { scale = 0.9 },
        animate = { shape = style.morph, background = soft, scale = quick },
        on_click = function() media.play_pause() end,
        Icon { playing and icons.pause or icons.play, size = 26, fill = 1, color = on_accent },
      },
      control("next", icons.next, function() media.next() end, media.can_next),
      Spacer {},
      ui.text(length and mmss(length) or "", { size = 11, color = muted }),
    },
  }
end

-- The sheets

local function sheet_header(title, trailing)
  return Row {
    align = "center", gap = 6, self = "stretch",
    ui.icon_button { icons.back, id = "back", on_click = function() go("main") end },
    ui.text(title, { size = 20, weight = "semibold", grow = 1 }),
    trailing or false,
  }
end

local function sheet_foot(text, icon, click)
  return Row {
    self = "stretch", justify = "end",
    ui.button { text, icon = icon, kind = "text", on_click = click },
  }
end

local function list_box(id, rows, empty)
  if #rows == 0 then return empty end
  return Scroll { id = id, max_height = 360, self = "stretch", Column { gap = 2, align = "stretch", rows } }
end

local function wifi_sheet()
  local w = network.wifi
  local rows = {}
  if w.enabled then
    for _, n in ipairs(network.networks()) do
      local level = math.min(5, (n.strength or 0) // 20 + 1)
      local new_secured = not n.saved and n.secure and not n.connected
      local attempt = network.attempt
      local failed = attempt and attempt.state == "failed" and attempt.ssid == n.ssid
      rows[#rows + 1] = ui.row {
        id = "net:" .. n.ssid, selected = n.connected, radius = 20,
        leading = (n.secure and icons.wifi_lock or icons.wifi)[level],
        title = n.ssid,
        subtitle = n.connecting and "Connecting\u{2026}" or failed and "Couldn't connect"
          or n.connected and "Connected" or n.saved and "Saved" or new_secured and "Needs a password" or "Open",
        -- The connected one only by its button, not by a stray click on the row.
        trailing = n.connected and ui.button { "Disconnect", id = "disconnect", kind = "text", size = "small",
                                               on_click = function() act(network.disconnect()) end } or nil,
        on_click = not n.connected and function()
          if n.connecting then return end
          if new_secured then hand_to("wifi") -- The panel asks for the password.
          else act(network.connect(n.ssid)) end
        end or nil,
      }
    end
  end
  return Column {
    gap = 12, self = "stretch",
    sheet_header("Wi-Fi", w.present and ui.switch { id = "wifi-switch", on = w.enabled,
                                                    on_change = function(on) act(network.set_wifi(on)) end } or nil),
    list_box("networks", rows, ui.empty {
      icon = w.enabled and icons.wifi[1] or icons.wifi_off,
      title = not w.enabled and "Wi-Fi is off" or w.ready and "No networks found" or "Looking for networks",
    }),
    sheet_foot("All networks", icons.tune, function() hand_to("wifi") end),
  }
end

local function bluetooth_sheet()
  local rows = {}
  if bluetooth.powered then
    for _, d in ipairs(bluetooth.devices()) do
      rows[#rows + 1] = ui.row {
        id = "dev:" .. d.id, selected = d.connected, radius = 20,
        leading = device_icons[d.icon] or icons.bluetooth,
        title = d.name,
        subtitle = d.busy and (d.busy:sub(1, 1):upper() .. d.busy:sub(2) .. "\u{2026}")
          or d.connected and ("Connected" .. (d.battery and (" \u{00b7} " .. d.battery .. "%") or ""))
          or d.paired and "Paired" or "Nearby: click to pair",
        on_click = function()
          if d.busy then return end
          if d.connected then act(bluetooth.disconnect(d.id))
          elseif d.paired then act(bluetooth.connect(d.id))
          else act(bluetooth.pair(d.id)) end
        end,
      }
    end
  end
  return Column {
    gap = 12, self = "stretch",
    sheet_header("Bluetooth", ui.switch {
      id = "bt-switch", on = bluetooth.powered,
      on_change = function(on)
        if act(bluetooth.set_powered(on)) and on then bluetooth.scan(true) end
      end,
    }),
    list_box("devices", rows, ui.empty {
      icon = bluetooth.powered and icons.search or icons.bluetooth_off,
      title = bluetooth.powered and "Looking for devices" or "Bluetooth is off",
    }),
    sheet_foot("All devices", icons.tune, function() hand_to("bluetooth") end),
  }
end

local function device_rows(kind, list)
  local rows = {}
  for _, d in ipairs(list) do
    rows[#rows + 1] = ui.row {
      id = kind .. ":" .. d.id, selected = d.default, radius = 20,
      leading = output_icons[d.kind] or (kind == "input" and icons.mic or icons.speaker),
      title = d.name,
      subtitle = d.muted and "Muted" or (math.floor(d.volume * 100 + 0.5) .. "%"),
      on_click = function() audio.set_default(kind, d.id) end,
    }
  end
  return rows
end

local function sound_sheet()
  local outputs, inputs = device_rows("output", audio.outputs()), device_rows("input", audio.inputs())
  return Column {
    gap = 12, self = "stretch",
    sheet_header("Sound"),
    Scroll {
      id = "sound-list", max_height = 400, self = "stretch",
      Column {
        gap = 14, align = "stretch",
        #outputs + #inputs == 0 and ui.empty { icon = icons.volume_off, title = "No sound devices" } or false,
        #outputs > 0 and ui.section { "Output", table.unpack(outputs) } or false,
        #inputs > 0 and ui.section { "Input", table.unpack(inputs) } or false,
      },
    },
    sheet_foot("Apps and devices", icons.tune, function() hand_to("mixer") end),
  }
end

-- The pages, sliding: a sheet comes in from the right, and goes back there.

local function body()
  local p = page.value
  if p == "main" then
    return Column {
      id = "page:main", gap = 14, self = "stretch",
      enter = { opacity = 0, translate_x = -40 }, exit = { opacity = 0, translate_x = -40 },
      animate = { opacity = ease { duration = 0.18, curve = "out" }, translate_x = style.slide },
      header, tiles, sliders, media_card,
    }
  end
  local build = p == "wifi" and wifi_sheet or p == "bluetooth" and bluetooth_sheet or sound_sheet
  return Column {
    id = "page:" .. p, self = "stretch",
    enter = { opacity = 0, translate_x = 60 }, exit = { opacity = 0, translate_x = 60 },
    animate = { opacity = ease { duration = 0.18, curve = "out" }, translate_x = style.slide },
    build(),
  }
end

local function footer()
  local text = message.value
    or (page.value == "wifi" and network.notice) or (page.value == "bluetooth" and bluetooth.notice) or nil
  if not text then return nil end
  return Row {
    id = "notice", padding = { 0, 6 }, enter = { opacity = 0 },
    ui.text(text, { size = 12, color = message.value and style.danger or style.on_variant, max_width = inner - 12,
                    wrap = true, max_lines = 2 }),
  }
end

local function floating() return compositor.mode() == "floating" end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = 0, -- Below the bar, which stays clickable; the bar closes it.
  output = "focused",
  keyboard = "on_demand",
  namespace = "callia-dashboard",
  visible = function() return open.value end,
  on_key = function(key)
    if key == "Escape" then
      if page.value ~= "main" then go("main") else close() end
      return true
    end
    return false
  end,

  Column {
    self = "stretch", align = "end",
    -- Under the bar at the top, or over the taskbar at the bottom (livia, floating).
    justify = function() return floating() and "end" or "start" end,
    padding = function() return floating() and { 0, 6, 6, 0 } or { 6, 6, 0, 0 } end,
    on_click = close,
    cursor = "default",
    Column {
      id = "card",
      width = width, padding = pad, gap = 10, radius = style.round(32),
      background = style.surface, border = 1, border_color = style.outline, shadow = style.shadow_high,
      clip = true,
      on_click = function() end,
      -- Grows out of the bar's corner, where the status is, and back into it.
      origin_x = 1, origin_y = function() return floating() and 1 or 0 end,
      enter = function() return { opacity = 0, scale = 0.88, translate_y = floating() and 16 or -16 } end,
      exit = function() return { opacity = 0, scale = 0.92, translate_y = floating() and 12 or -12 } end,
      animate = {
        opacity = ease { duration = 0.2, curve = "out" },
        scale = style.slide, translate_y = style.slide,
        height = spring { stiffness = 380, damping = 36 },
      },
      body,
      footer,
    },
  },
}
