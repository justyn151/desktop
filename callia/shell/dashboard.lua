-- The dashboard: the first stop from the bar's status (click it, or
-- `callia msg dashboard toggle`), in Material 3 Expressive's way.
--
--   the time and date, Wallpaper and Settings
--   quick settings as tiles: Wi-Fi, Bluetooth, sound, the microphone, do not
--     disturb, dark mode. A tile turns its setting on or off; one that's on
--     is filled and its corners tighten. The arrow on Wi-Fi, Bluetooth and
--     sound opens their sheet.
--   volume and brightness sliders
--   what's playing, in its cover's colours: the cover, the track, the
--     timeline dancing to the sound (drag it to seek), previous, play or
--     pause (turning while it plays), next
--
-- The sheets slide in over it: Wi-Fi's networks, Bluetooth's devices (it
-- searches while the sheet shows), the outputs and microphones. Escape or
-- the arrow goes back; the full panels (and the mixer's apps) are a click
-- away at the sheet's foot. A click outside closes it.

local place = require("barlayout").panel()
local ui = require "ui"
local timefmt = require "timefmt"
local conf = require "conf"
local player = require "player"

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
  brightness = "brightness_6", wallpaper = "wallpaper", settings = "settings", widgets = "widgets",
  back = "arrow_back", forward = "chevron_right", tune = "tune", search = "bluetooth_searching",
  play = "play_arrow", pause = "pause", next = "skip_next", previous = "skip_previous", music = "music_note",
  speaker = "speaker", headphones = "headphones", headset = "headset_mic", hdmi = "settings_input_hdmi",
  bluetooth_audio = "bluetooth_audio", usb = "usb",
  keyboard = "keyboard", mouse = "mouse", gamepad = "sports_esports", phone = "smartphone",
  computer = "computer", display = "monitor",
  airplane = "flight", screenshot = "screenshot_region", clipboard = "content_paste",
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
callia.on_change(function() return open.value end, function(on) if on then ui.only("dashboard") end end) -- One open at a time.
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
  player.showing("dashboard", false) -- Its timeline follows the sound only while it shows.
end

local function show()
  open.value, page.value, message.value = true, "main", nil
  player.showing("dashboard", true)
end

-- What opened it, when it says (ui.from: a chip on the bar): the card grows
-- out of it and shrinks back into it.
local origin = state(nil)
place.follow(function() return origin.value end, function() return width end, "card") -- Under what opened it.

callia.on_message(function(what, which, ...)
  if what == "toggle" then
    -- toggle's words after it are where the chip is.
    if open.value then close() else origin.value = ui.origin(which, ...) show() end
  elseif what == "show" then
    if not open.value then origin.value = ui.origin(...) end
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

-- The header: the time and date, then editing the tiles (Done while it
-- does), the desktop's widgets, the wallpapers and Settings.

local editing = state(false) -- The tiles being arranged.

local function header()
  return Row {
    align = "center", gap = 4, padding = { 0, 4 },
    Column {
      grow = 1, gap = 0,
      ui.roll { clock.format(timefmt.twelve() and "%-I:%M" or "%H:%M"), id = "time", font = style.font, size = 34, weight = 700, stretch = 62, round = 100,
                color = style.on_surface },
      ui.text(clock.format("%A, %-d %B"), { size = 13, color = style.on_variant }),
    },
    editing.value and ui.button { "Done", id = "tiles:done", kind = "tonal", size = "small",
                                  on_click = function() editing.value = false end }
      or ui.icon_button { "edit", id = "tiles:edit", kind = "tonal", on_click = function() editing.value = true end },
    ui.icon_button { icons.widgets, id = "desktop", kind = "tonal",
                     on_click = function() close() callia.send("desktop", "show") end },
    ui.icon_button { icons.wallpaper, id = "wallpapers", kind = "tonal",
                     on_click = function() hand_to("wallpapers") end },
    ui.icon_button { icons.settings, id = "settings", kind = "tonal",
                     on_click = function() close() apps.run("callia app settings") end },
  }
end

-- Quick settings

-- A tile: the setting's icon, its name and state. Off, a pill on the
-- container; on, filled with the primary colour, its corners tighter. With
-- open_page, an arrow at its end opens that sheet. Both lit across a
-- diagonal: on, the primary leaning into the tertiary; off, the high
-- container fading to the plain one.
local cell = math.floor((inner - 3 * 8) / 4) -- Four small tiles to a row; a wide one is two.

-- A small tile: the icon alone in a square, its shape and fill saying
-- whether it's on; a right-click opens its sheet, where it has one.
local function small_tile(t)
  local on = t.on
  local h = 64
  return Box {
    id = "tile:" .. t.id, width = cell, height = h, justify = "center", align = "center", cursor = "pointer",
    radius = style.round(on and 20 or h / 2),
    background = on and style.primary or style.container_high,
    hovered = { background = style.hover(on and style.primary or style.container_high, on and style.on_primary or style.on_surface) },
    pressed = { scale = 0.95, radius = style.round(14) },
    animate = { background = soft, radius = style.morph, scale = quick },
    on_click = function(button)
      if button == "right" and t.open_page and not t.editing then go(t.open_page)
      elseif t.on_click then t.on_click() end
    end,
    on_drag = t.on_drag,
    Icon { t.icon, size = 24, fill = on and 1 or 0, animate = { fill = soft },
           color = on and style.on_primary or style.on_surface },
  }
end

local function tile(t)
  if t.small then return small_tile(t) end
  local on = t.on
  local background = on and style.primary or style.container_high
  local gradient = on and { style.primary, callia.mix(style.primary, style.tertiary, 0.4), angle = 135 }
                       or { style.container_high, style.container, angle = 135 }
  local ink = on and style.on_primary or style.on_surface
  local sub = on and callia.alpha(style.on_primary, 0.8) or style.on_variant
  local h = 64
  return Row {
    id = "tile:" .. t.id, width = 2 * cell + 8, height = h, gap = 0, align = "center", clip = true,
    radius = style.round(on and 20 or h / 2), background = background, gradient = gradient, cursor = "pointer",
    pressed = { scale = 0.97, radius = style.round(14) },
    animate = { background = soft, radius = style.morph, scale = quick },
    Row {
      grow = 1, height = h, gap = 10, padding = { 0, 6, 0, 12 }, align = "center",
      hovered = { background = callia.alpha(ink, 0.08) }, animate = { background = soft },
      on_click = t.on_click, on_drag = t.on_drag,
      Box {
        width = 40, height = 40, justify = "center", align = "center",
        shape = on and "cookie9" or "circle",
        background = on and callia.alpha(style.on_primary, 0.16) or style.secondary_container,
        animate = { shape = style.morph, background = soft },
        Icon { t.icon, size = 20, fill = on and 1 or 0, animate = { fill = soft }, color = on and ink or style.on_secondary_container },
      },
      Column {
        grow = 1, gap = 0,
        ui.text(t.title, { size = 14, weight = "semibold", color = ink, max_width = t.open_page and 84 or 120,
                           wrap = true, max_lines = 1 }),
        ui.text(t.subtitle or (on and "On" or "Off"), { size = 12, color = sub, max_width = t.open_page and 84 or 120,
                                                         marquee = not style.reduced_motion or nil,
                                                         wrap = style.reduced_motion or nil,
                                                         max_lines = style.reduced_motion and 1 or nil }),
      },
    },
    t.open_page and not t.editing and Box {
      id = "more:" .. t.id, width = 40, height = h, justify = "center", align = "center",
      hovered = { background = callia.alpha(ink, 0.08) }, animate = { background = soft },
      on_click = function() go(t.open_page) end,
      Box { width = 1, height = 24, background = callia.alpha(ink, 0.2), translate_x = -20 },
      Icon { icons.forward, size = 20, color = ink },
    } or false,
  }
end

-- Each kind says what its tile shows; the grid makes it, small or wide.
local function spec(t) return t end

local function wifi_tile()
  local w = network.wifi
  if not network.present then return nil end
  local subtitle
  if not w.enabled then subtitle = "Off"
  elseif network.kind == "wifi" then subtitle = network.ssid or "Connected"
  elseif network.kind == "ethernet" then subtitle = "Ethernet"
  else subtitle = "Not connected" end
  local level = math.min(5, (network.strength or 0) // 20 + 1)
  return spec {
    id = "wifi", title = "Wi-Fi", subtitle = subtitle, on = w.enabled,
    icon = not w.enabled and icons.wifi_off or network.kind == "ethernet" and icons.ethernet or icons.wifi[level],
    on_click = function() act(network.set_wifi(not w.enabled)) end, open_page = "wifi",
  }
end

local function bluetooth_tile()
  if not bluetooth.present then return nil end
  local device = bluetooth.device
  return spec {
    id = "bluetooth", title = "Bluetooth", on = bluetooth.powered,
    subtitle = not bluetooth.powered and "Off" or device or "On",
    icon = not bluetooth.powered and icons.bluetooth_off or device and icons.bluetooth_on or icons.bluetooth,
    on_click = function() act(bluetooth.set_powered(not bluetooth.powered)) end, open_page = "bluetooth",
  }
end

local function sound_tile()
  local out = audio.output
  if not out.present then return nil end
  return spec {
    id = "sound", title = "Sound", on = not out.muted, subtitle = out.muted and "Muted" or out.name,
    icon = out.muted and icons.volume_off or icons.volume,
    on_click = function() audio.toggle_muted() end, open_page = "sound",
  }
end

local function mic_tile()
  local mic = audio.input
  if not mic.present then return nil end
  return spec {
    id = "mic", title = "Microphone", on = not mic.muted, subtitle = mic.muted and "Muted" or "On",
    icon = mic.muted and icons.mic_off or icons.mic,
    on_click = function() audio.toggle_input_muted() end,
  }
end

local function dnd_tile()
  if not notifications.present then return nil end
  return spec {
    id = "dnd", title = "Do not disturb", on = notifications.dnd,
    subtitle = notifications.dnd and "On" or (notifications.unread > 0 and (notifications.unread .. " unread") or "Off"),
    icon = notifications.dnd and icons.dnd or icons.bell,
    on_click = function() notifications.toggle_dnd() end,
  }
end

local function dark_tile()
  return spec {
    id = "dark", title = "Dark mode", on = theme.dark,
    subtitle = conf.get("style", "mode", "dark") == "auto" and "Auto" or nil,
    icon = theme.dark and icons.dark or icons.light,
    on_click = function() conf.set(conf.path, "style", "mode", theme.dark and "light" or "dark") end,
  }
end

local function airplane_tile()
  if not network.present and not bluetooth.present then return nil end
  local on = not (network.present and network.wifi.enabled) and not (bluetooth.present and bluetooth.powered)
  return spec {
    id = "airplane", title = "Airplane mode", on = on, icon = icons.airplane,
    on_click = function()
      if network.present then act(network.set_wifi(on)) end
      if bluetooth.present then act(bluetooth.set_powered(on)) end
    end,
  }
end

local function screenshot_tile()
  return spec {
    id = "screenshot", title = "Screenshot", subtitle = "A part of the screen", on = false, icon = icons.screenshot,
    on_click = function() close() callia.after(0.4, function() exec.run("shot -r") end) end,
  }
end

local function clipboard_tile()
  return spec {
    id = "clipboard", title = "Clipboard", subtitle = "What was copied", on = false, icon = icons.clipboard,
    on_click = function() hand_to("clipboard") end,
  }
end

-- Every kind of tile, by name: its maker, and how the list of the ones
-- to add shows it.
local kinds = {
  wifi = { wifi_tile, "Wi-Fi", "wifi" }, bluetooth = { bluetooth_tile, "Bluetooth", "bluetooth" },
  sound = { sound_tile, "Sound", "volume_up" }, mic = { mic_tile, "Microphone", "mic" },
  dnd = { dnd_tile, "Do not disturb", "do_not_disturb_on" }, dark = { dark_tile, "Dark mode", "dark_mode" },
  airplane = { airplane_tile, "Airplane mode", "flight" }, screenshot = { screenshot_tile, "Screenshot", "screenshot_region" },
  clipboard = { clipboard_tile, "Clipboard", "content_paste" },
}
local kind_order = { "wifi", "bluetooth", "sound", "mic", "dnd", "dark", "airplane", "screenshot", "clipboard" }

-- Which tiles, in what order and size: dashboard.conf beside callia.conf,
-- one line "tiles = wifi:wide bluetooth:wide mic ...". Its own file, so a
-- change doesn't run the dashboard again (callia.conf would).
local tiles_path = callia.directory .. "/dashboard.conf"
local default_tiles = "wifi:wide bluetooth:wide sound:wide mic:wide dnd:wide dark:wide"
local function read_tiles()
  local text = default_tiles
  local f = io.open(tiles_path)
  if f then
    for line in f:lines() do
      local v = line:match("^%s*tiles%s*=%s*(.-)%s*$")
      if v then text = v end
    end
    f:close()
  end
  local list = {}
  for word in text:gmatch("%S+") do
    local name, size = word:match("^([%w_]+):?(%a*)$")
    if name and kinds[name] then list[#list + 1] = { name = name, wide = size == "wide" } end
  end
  return list
end
local chosen = state(read_tiles())
local function save_tiles(list)
  chosen.value = list
  local words = {}
  for _, t in ipairs(list) do words[#words + 1] = t.name .. (t.wide and ":wide" or "") end
  local temp = tiles_path .. ".new"
  local f = io.open(temp, "w")
  if not f then return end
  f:write("# The dashboard's tiles, in order; :wide for the two-cell size. Written by the dashboard.\n")
  f:write("tiles = " .. table.concat(words, " ") .. "\n")
  f:close()
  os.rename(temp, tiles_path)
end
local function copy(list)
  local out = {}
  for i, t in ipairs(list) do out[i] = { name = t.name, wide = t.wide } end
  return out
end

local tile_page = state(1)
local tile_drag = state(nil) -- { name, offset_x, offset_y }

-- A tile dragged in edit mode takes the place of the one under the
-- pointer, live; let go, the order is saved.
local function drag_tile(name, fx, fy, phase, sx, sy)
  if phase == "start" then
    local b = callia.bounds("tile:" .. name)
    if b then tile_drag.value = { name = name, offset_x = b.x + fx * b.width - sx, offset_y = b.y + fy * b.height - sy } end
    return
  end
  local d = tile_drag.value
  if not d or d.name ~= name then return end
  if phase == "end" then
    tile_drag.value = nil
    save_tiles(chosen.value)
    return
  end
  local x, y = sx + d.offset_x, sy + d.offset_y
  local list = chosen.value
  local from, to
  for i, t in ipairs(list) do
    if t.name == name then from = i end
    local b = callia.bounds("tile:" .. t.name)
    if b and t.name ~= name and x >= b.x and x < b.x + b.width and y >= b.y and y < b.y + b.height then to = i end
  end
  if from and to and from ~= to then
    local now = copy(list)
    local moved = table.remove(now, from)
    table.insert(now, to, moved)
    chosen.value = now
  end
end

local function resize(name)
  local now = copy(chosen.value)
  for _, t in ipairs(now) do if t.name == name then t.wide = not t.wide end end
  save_tiles(now)
end

local function remove(name)
  local now = {}
  for _, t in ipairs(chosen.value) do if t.name ~= name then now[#now + 1] = { name = t.name, wide = t.wide } end end
  save_tiles(now)
end

local function add(name)
  local now = copy(chosen.value)
  now[#now + 1] = { name = name, wide = false }
  save_tiles(now)
end

-- Chips over as many rows as they need, by their labels' rough widths.
local function wrapped(chips)
  local rows, row, used = {}, nil, inner
  for _, c in ipairs(chips) do
    local w = 56 + 7 * #(c.label or "")
    if used + w > inner then row = { gap = 6 } rows[#rows + 1] = row used = 0 end
    row[#row + 1] = c.widget
    used = used + w + 6
  end
  local out = { gap = 6, align = "start" }
  for _, r in ipairs(rows) do out[#out + 1] = Row(r) end
  return Column(out)
end

-- The tiles in rows of four cells, a wide one taking two; three rows to a
-- page, paged by the dots or the wheel. In edit mode every row shows, a
-- click changes a tile's size, its badge removes it and a drag moves it.
local rows_per_page = 3
local function tiles()
  local made = {}
  for _, t in ipairs(chosen.value) do
    local item = kinds[t.name][1]()
    if item then
      item.small = not t.wide
      if editing.value then
        item.editing = true
        item.on_click = function() resize(t.name) end
        item.on_drag = function(fx, fy, phase, sx, sy) drag_tile(t.name, fx, fy, phase, sx, sy) end
        item.open_page = nil
        local dragged = tile_drag.value and tile_drag.value.name == t.name
        item = Box {
          id = "edit:" .. t.name, scale = dragged and 1.02 or 1, opacity = dragged and 0.85 or 1,
          animate = { position = style.slide, scale = style.quick, opacity = style.soft },
          tile(item),
          -- Its remove badge, on the top-right corner.
          Box { id = "remove:" .. t.name, width = 22, height = 22, radius = style.round(11), justify = "center", align = "center",
                self = "start", translate_x = (t.wide and (2 * cell + 8) or cell) - 16, translate_y = -6,
                background = style.danger, cursor = "pointer", pressed = { scale = 0.9 },
                animate = { scale = style.quick },
                on_click = function() remove(t.name) end,
                Icon { "remove", size = 16, color = style.on_danger } },
        }
      else
        item = Box { id = "slot:" .. t.name, animate = { position = style.slide }, tile(item) }
      end
      made[#made + 1] = { widget = item, cells = t.wide and 2 or 1 }
    end
  end
  -- Rows of four cells.
  local rows, row, used = {}, nil, 4
  for _, m in ipairs(made) do
    if used + m.cells > 4 then row = { gap = 8 } rows[#rows + 1] = row used = 0 end
    row[#row + 1] = m.widget
    used = used + m.cells
  end
  local pages = math.max(1, math.ceil(#rows / rows_per_page))
  local at = math.min(tile_page.value, pages)
  local shown = { gap = 8, align = "start" }
  for i, r in ipairs(rows) do
    if editing.value or (i > (at - 1) * rows_per_page and i <= at * rows_per_page) then shown[#shown + 1] = Row(r) end
  end
  -- Under them: the page's dots (the edit button is in the header).
  local dots = { gap = 6, align = "center" }
  if pages > 1 and not editing.value then
    for i = 1, pages do
      dots[#dots + 1] = Box { id = "dot:" .. i, height = 8, width = i == at and 20 or 8, radius = 4, cursor = "pointer",
                              background = i == at and style.primary or style.outline_variant,
                              animate = { width = style.quick, background = style.soft },
                              on_click = function() tile_page.value = i end }
    end
  end
  local foot = #dots > 0 and Row {
    id = "tiles:foot", self = "stretch", justify = "center", align = "center", padding = { 0, 4 },
    Row(dots),
  } or false
  -- While editing: the kinds not shown, to add.
  local more
  if editing.value then
    local here = {}
    for _, t in ipairs(chosen.value) do here[t.name] = true end
    local chips = {}
    for _, name in ipairs(kind_order) do
      if not here[name] then
        chips[#chips + 1] = { label = kinds[name][2],
                              widget = ui.chip { kinds[name][2], id = "add:" .. name, kind = "assist", icon = kinds[name][3],
                                                 on_click = function() add(name) end } }
      end
    end
    more = #chips > 0 and Column {
      id = "tiles:add", gap = 8, self = "stretch", enter = { opacity = 0 }, exit = { opacity = 0 },
      ui.text("Add a tile", { size = 13, weight = "semibold", color = style.primary }),
      wrapped(chips),
    } or nil
  end
  return Column {
    id = "tiles", gap = 8, self = "stretch",
    on_scroll = pages > 1 and not editing.value and function(down)
      tile_page.value = math.max(1, math.min(pages, at + (down > 0 and 1 or -1)))
    end or nil,
    Column(shown),
    foot,
    more,
  }
end

-- Sliders

local function sliders()
  local out = audio.output
  return Column {
    id = "sliders", gap = 6, self = "stretch",
    out.present and ui.slider {
      id = "volume", size = "large", width = inner, value = math.min(1, out.volume),
      -- The low end mutes (and shows it), the high end steps up.
      from = out.muted and "volume_off" or "volume_mute", to = "volume_up",
      on_from = function() audio.toggle_muted() end,
      on_change = function(v) audio.set_volume(v) end,
    } or false,
    brightness.present and ui.slider {
      id = "brightness", size = "large", width = inner, value = brightness.percent / 100,
      from = "brightness_low", to = "brightness_high",
      on_change = function(v) brightness.set(math.max(1, math.floor(v * 100 + 0.5))) end,
    } or false,
  }
end

-- What's playing: the player card (lib/player.lua), in its cover's colours.

local function media_card() return player.card { id = "media", width = inner } end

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
  return Scroll { id = id, max_height = 360, fade = style.edge_fade, self = "stretch", Column { gap = 2, align = "stretch", rows } }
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
        id = "net:" .. n.ssid, selected = n.connected, radius = style.round(20),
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
        id = "dev:" .. d.id, selected = d.connected, radius = style.round(20),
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
      id = kind .. ":" .. d.id, selected = d.default, radius = style.round(20),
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
      id = "sound-list", max_height = 400, fade = style.edge_fade, self = "stretch",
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
      animate = { opacity = style.fade, translate_x = style.slide },
      header, tiles, sliders, media_card,
    }
  end
  local build = p == "wifi" and wifi_sheet or p == "bluetooth" and bluetooth_sheet or sound_sheet
  return Column {
    id = "page:" .. p, self = "stretch",
    enter = { opacity = 0, translate_x = 60 }, exit = { opacity = 0, translate_x = 60 },
    animate = { opacity = style.fade, translate_x = style.slide },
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
    self = "stretch",
    -- Beside the bar, on its edge (lib/barlayout.lua).
    align = place.align, justify = place.justify, padding = place.padding,
    on_click = close,
    cursor = "default",
    Column(ui.motion("panel", {
      origin = function() return origin.value end, corner = place.corner,
      bottom = function() return place.corner().bottom ~= nil end,
    }, {
      id = "card",
      width = width, padding = pad, gap = 10, radius = style.round(28),
      align = "start", -- While it's narrower than its content, the content's corner shows.
      -- The surface, its top tinted with the primary, so the panel has light.
      background = style.panel,
      gradient = { callia.mix(style.surface, style.primary, 0.12), style.surface, angle = 90 },
      shadow = style.shadow_high,
      clip = true,
      on_click = function() end,
      -- The content at its own width, so it doesn't reflow as the card
      -- grows: the card clips it, and it fades in.
      Column {
        id = "content", width = width - 2 * pad, gap = 10,
        enter = { opacity = 0 }, exit = { opacity = 0 },
        animate = { opacity = style.fade },
        body,
        footer,
      },
    })),
  },
}
