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
local layer_hover = callia.alpha(theme.foreground, 0.08)

local quick = style.quick
local slide = spring { stiffness = 300, damping = 28 }
local soft = style.soft

local icons = {
  bell = "\u{f009a}", close = "\u{f0156}", info = "\u{f02fc}", warning = "\u{f0026}", error = "\u{f0159}",
  mail = "\u{f01ee}", download = "\u{f01da}", battery = "\u{f0079}", wifi = "\u{f05a9}",
  bluetooth = "\u{f00af}", music = "\u{f075a}", camera = "\u{f0100}", calendar = "\u{f00ed}",
  update = "\u{f06b0}", chat = "\u{f0b79}", check = "\u{f012c}",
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

-- The picture: the image it sent, its icon from the theme, a glyph, or
-- the app's first letter, in a rounded square.
local function picture(n, size, critical)
  if preview(n) then
    return Box { width = size, height = size, radius = style.round(size * 0.28), background = callia.alpha(primary, 0.16),
                 Icon { icons.camera, size = size * 0.5, color = primary } }
  end
  local file = n.image or (n.icon and apps.icon(n.icon)) or (n.desktop and apps.icon(n.desktop))
  if file then
    return Box {
      width = size, height = size, radius = style.round(size * 0.28), clip = true,
      Image { file, width = size, height = size, fit = n.image and "cover" or "contain" },
    }
  end
  local glyph = n.icon and glyph_for(n.icon)
  local tint = critical and theme.urgent or primary
  return Box {
    width = size, height = size, radius = style.round(size * 0.28),
    background = callia.alpha(tint, 0.16),
    glyph and Icon { glyph, size = size * 0.5, color = tint }
      or label(((n.app ~= "" and n.app or n.summary):sub(1, 1)):upper(), size * 0.42, tint, "bold"),
  }
end

local function close_button(id, click)
  return Box {
    id = id, width = 24, height = 24, radius = style.round(12),
    hovered = { background = layer_hover }, pressed = { scale = 0.9 },
    animate = { background = soft, scale = quick },
    on_click = click,
    Icon { icons.close, size = 14, color = on_variant },
  }
end

-- A button that destroys something (its key is "delete") is red.
local function action_button(n, a)
  local kind = style.button(a.key == "delete" and "danger" or "tonal")
  return Box {
    id = "a" .. n.id .. a.key, grow = 1, height = 34, radius = style.round(17), padding = { 0, 12 },
    background = kind.background,
    hovered = { background = kind.hovered }, pressed = { scale = 0.97 },
    animate = { background = soft, scale = quick },
    on_click = function() notifications.invoke(n.id, a.key) end,
    label(a.label, 13, kind.text, "semibold"),
  }
end

local function card(n)
  local critical = n.urgency == "critical"
  local actions = {}
  for _, a in ipairs(n.actions) do actions[#actions + 1] = action_button(n, a) end
  return Column {
    id = "n" .. n.id,
    width = width, padding = pad, gap = 12, radius = style.round(24),
    background = surface,
    border = critical and 1.5 or 1,
    border_color = critical and callia.alpha(theme.urgent, 0.7) or callia.alpha(on_surface, 0.07),
    shadow = style.shadow_high,
    clip = true,
    hovered = { background = callia.mix(surface, on_surface, 0.03) },
    cursor = n.default and "pointer" or "default",
    on_click = function(button)
      if button == "right" then notifications.dismiss_all()
      elseif button == "left" and n.default then notifications.invoke(n.id)
      else notifications.dismiss(n.id) end
    end,
    -- In from the right, out to the right; the rest close up.
    enter = { opacity = 0, translate_x = 80, scale = 0.96 },
    exit = { opacity = 0, translate_x = 80, scale = 0.96 },
    animate = { opacity = ease { duration = 0.2, curve = "out" }, translate_x = slide, scale = slide,
                background = soft },
    Row {
      gap = 12, align = "start",
      picture(n, icon_size, critical),
      Column {
        gap = 3, grow = 1,
        Row {
          gap = 6, height = 20,
          label(n.app ~= "" and n.app or "Notification", 12, critical and theme.urgent or on_variant, "semibold"),
          label("\u{00b7}", 12, on_variant),
          label(when(n.time), 12, on_variant),
          Spacer {},
          close_button("x" .. n.id, function() notifications.dismiss(n.id) end),
        },
        n.summary ~= "" and Text {
          n.summary, font = font .. ":bold", size = 15, color = on_surface,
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
      width = width - 2 * pad, height = math.floor((width - 2 * pad) * 9 / 16), radius = style.round(14), clip = true,
      background = container,
      Image { preview(n), width = width - 2 * pad, height = math.floor((width - 2 * pad) * 9 / 16), fit = "cover" },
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
