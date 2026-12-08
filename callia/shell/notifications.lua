-- Notifications as cards: they slide in at the top right, under the bar,
-- newest on top, and the stack closes up as one leaves. Under livia in
-- floating mode, where the bar is a taskbar along the bottom, they stack up
-- from the bottom right instead, above its clock, the newest at the bottom. callia is the
-- notification server; this draws what it holds.
--
-- A click runs the notification's default action, or dismisses it when it
-- has none; a middle click dismisses it, a right click dismisses them all.
-- The pointer over the stack holds every card's timer. Links in the body
-- open in the browser. While the history panel (history.lua) is open, the
-- cards step aside: what comes in lands there.

-- callia.conf's [notifications] (Settings sets them):
local conf = require "conf"
local timeout = conf.get("notifications", "timeout", 4)         -- Seconds a card stays (low urgency: 60% of it); critical ones stay.
local max_visible = conf.get("notifications", "max_visible", 4) -- Cards on screen; more wait for a place, critical ones first.
local history = conf.get("notifications", "history", 100)       -- Kept in the history panel.
notifications.setup { timeout = timeout, max_visible = max_visible, history = history }

local ui = require "ui"
local transient = ui.motion("transient", { edge = "right" }) -- Cards come in from the side and go back out.
local font = style.font
local width = 380       -- A card.
local margin = 6        -- From the screen's edge, and below the bar.
local pad = 14
local icon_size = 44
local text_width = width - 2 * pad - icon_size - 12

local tone = style.tone
local surface = style.surface
local container = style.container
local container_high = style.container_high
local on_surface = style.on_surface
local on_variant = style.on_variant
local primary = style.primary
local on_primary = style.on_primary
local danger = style.danger

local quick = style.quick
local soft = style.soft

local icons = {
  bell = "notifications", close = "close", info = "info", warning = "warning", error = "error",
  mail = "mail", download = "download", battery = "battery_full", wifi = "wifi",
  bluetooth = "bluetooth", music = "music_note", camera = "photo_camera", calendar = "calendar_today",
  update = "update", chat = "chat", check = "check",
}

-- Icon theme names callia can't find as files, drawn as glyphs instead.
local glyphs = {
  { "dialog%-information", icons.info }, { "dialog%-warning", icons.warning }, { "dialog%-error", icons.error },
  { "^mail", icons.mail }, { "download", icons.download }, { "^battery", icons.battery },
  { "^network", icons.wifi }, { "wifi", icons.wifi }, { "bluetooth", icons.bluetooth },
  { "^audio", icons.music }, { "^media", icons.music }, { "camera", icons.camera },
  { "calendar", icons.calendar }, { "appointment", icons.calendar }, { "update", icons.update },
  { "^im%-", icons.chat }, { "emblem%-ok", icons.check },
}

local function glyph_for(name)
  for _, g in ipairs(glyphs) do
    if name:find(g[1]) then return g[2] end
  end
  return nil
end

local function label(text, size, color, weight)
  return Text { text, font = font .. (weight and (":" .. weight) or ""), size = size, color = color }
end

-- "now", "5 min", "2 h", or the time it came; built again each minute.
local function when(t)
  clock.format("%H:%M")
  local ago = os.time() - t
  if ago < 60 then return "now" end
  if ago < 3600 then return (ago // 60) .. " min" end
  if ago < 6 * 3600 then return (ago // 3600) .. " h" end
  return os.date("%H:%M", t)
end

-- A screenshot's image is shown whole under the text, not as the picture.
local function preview(n)
  return n.image and n.category and n.category:find("screenshot") and n.image or nil
end

-- The picture: the image it sent in a rounded square; else its icon from
-- the theme, a glyph or the app's first letter in a cookie, Material 3
-- Expressive's shape for an avatar. Critical ones in the danger colours.
local function picture(n, size, critical)
  local badge_bg = critical and style.danger_container or style.secondary_container
  local badge_ink = critical and style.on_danger_container or style.on_secondary_container
  if preview(n) then
    return Box { width = size, height = size, shape = "cookie9", justify = "center", align = "center",
                 background = badge_bg, Icon { icons.camera, size = size * 0.5, color = badge_ink } }
  end
  if n.image then
    return Box {
      width = size, height = size, radius = style.round(size * 0.32), clip = true,
      Image { n.image, width = size, height = size, radius = style.round(size * 0.32), fit = "cover" },
    }
  end
  local file = (n.icon and apps.icon(n.icon)) or (n.desktop and apps.icon(n.desktop))
  local glyph = not file and n.icon and glyph_for(n.icon)
  return Box {
    width = size, height = size, shape = "cookie9", justify = "center", align = "center", background = badge_bg,
    file and Image { file, width = size * 0.62, height = size * 0.62, fit = "contain" }
      or glyph and Icon { glyph, size = size * 0.5, fill = 1, color = badge_ink }
      or label(((n.app ~= "" and n.app or n.summary):sub(1, 1)):upper(), size * 0.42, badge_ink, "bold"),
  }
end

local function card(n)
  local critical = n.urgency == "critical"
  local actions = {}
  for _, a in ipairs(n.actions) do
    -- One that destroys something (its key is "delete") in the danger colour.
    actions[#actions + 1] = ui.button { a.label, id = "a" .. n.id .. a.key, size = "small", grow = 1,
                                        kind = a.key == "delete" and "danger" or "tonal",
                                        on_click = function() notifications.invoke(n.id, a.key) end }
  end
  local background = critical and callia.mix(style.container, style.danger_container, 0.35) or style.container
  return Column {
    id = "n" .. n.id,
    width = width, padding = pad, gap = 12, radius = style.round(28),
    background = background,
    border = critical and 1.5 or 0, border_color = critical and callia.alpha(danger, 0.6) or nil,
    shadow = style.shadow_high,
    clip = true,
    hovered = { background = style.hover(background, on_surface) },
    -- A large card squeezes less: its corners from 28 to 20.
    pressed = { radius = style.round(20), scale = 0.985 },
    cursor = n.default and "pointer" or "default",
    on_click = function(button)
      if button == "right" then notifications.dismiss_all()
      elseif button == "left" and n.default then notifications.invoke(n.id)
      else notifications.dismiss(n.id) end
    end,
    -- In from the side, out to it; the rest close up.
    enter = transient.enter, exit = transient.exit,
    animate = { opacity = style.fade, translate_x = style.slide, scale = style.slide,
                radius = style.quick,
                background = soft, height = style.slide },
    Row {
      gap = 12, align = "start",
      picture(n, icon_size, critical),
      Column {
        gap = 3, grow = 1,
        Row {
          gap = 6, height = 22, align = "center",
          label(n.app ~= "" and n.app or "Notification", 12, critical and danger or on_variant, "semibold"),
          label("\u{00b7}", 12, on_variant),
          label(when(n.time), 12, on_variant),
          Spacer {},
          ui.icon_button { icons.close, id = "x" .. n.id, size = 28,
                           on_click = function() notifications.dismiss(n.id) end },
        },
        n.summary ~= "" and Text {
          n.summary, font = font, weight = 650, size = 15, color = on_surface,
          wrap = true, max_lines = 2, width = text_width,
        } or false,
        n.body ~= "" and Text {
          n.body, font = font, size = 13, color = on_variant, markup = true,
          wrap = true, max_lines = 4, width = text_width,
          on_link = notifications.open_link,
        } or false,
      },
    },
    preview(n) and Box {
      width = width - 2 * pad, height = math.floor((width - 2 * pad) * 9 / 16), radius = style.round(18), clip = true,
      background = container,
      Image { preview(n), width = width - 2 * pad, height = math.floor((width - 2 * pad) * 9 / 16),
              radius = style.round(18), fit = "cover" },
    } or false,
    #actions > 0 and Row { gap = 8, actions } or false,
  }
end

-- livia's floating mode: the taskbar is at the bottom, and so are the cards.
local function from_bottom() return compositor.mode() == "floating" end

return Layer {
  layer = "overlay",
  anchor = "right",
  exclusive = 0, -- Below the bar.
  output = "focused",
  width = width + 2 * margin + 24, -- Room for the shadow and the slide.
  input = "shape",                 -- Clicks between and below the cards reach the windows.
  namespace = "callia-notifications",
  visible = function() return notifications.count > 0 and not notifications.viewing end,

  Column {
    self = "stretch", align = "end",
    justify = function() return from_bottom() and "end" or "start" end,
    padding = function() return from_bottom() and { 0, margin, margin, 0 } or { margin, margin, 0, 0 } end,
    Column {
      on_hover = function(inside) notifications.hold(inside) end,
      List {
        gap = 10,
        function()
          local cards, popups = {}, notifications.popups()
          -- Newest first: on top under a top bar, nearest the taskbar above one.
          local bottom = from_bottom()
          for i = 1, #popups do cards[i] = card(popups[bottom and #popups + 1 - i or i]) end
          return cards
        end,
      },
    },
  },
}
