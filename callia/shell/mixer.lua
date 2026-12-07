-- The sound panel: drops from the bar's volume chip (right-click it, or
-- `callia msg mixer toggle`). Four tabs:
--
--   Output    every output: its level, mute, and which one is the default
--   Input     every microphone, the same
--   Apps      what's playing: each stream's level, and the output it plays on
--   Devices   each sound card's profile (HDMI, Bluetooth A2DP or HFP, Off)
--
-- Drag or scroll a slider to set a level, click a device's badge to mute
-- it and its name to make it the default. A click outside closes it, and
-- once it has been clicked it takes keys: Escape closes, 1 to 4 or Tab pick
-- the tab, Left and Right change the default output's level, M mutes it.

local font = style.font
local width = 400       -- The card.
local pad = 16
local inner = width - 2 * pad
local badge = 40
local percent_width = 42
local row_pad = 10
local slider_width = inner - 2 * row_pad - badge - 12 - 12 - percent_width
local column_width = slider_width + 12 + percent_width -- Beside the badge.

local tone = style.tone
local surface = style.surface
local container = style.container
local container_high = style.container_high
local on_surface = style.on_surface
local on_variant = style.on_variant
local primary = style.primary
local on_primary = style.on_primary
local track = callia.alpha(theme.foreground, 0.12)
local layer_hover = callia.alpha(theme.foreground, 0.07)
local clear = style.clear

local quick = style.quick
local soft = style.soft

local icons = {
  speaker = "speaker", headphones = "headphones", headset = "headset_mic", hdmi = "settings_input_hdmi",
  bluetooth = "bluetooth_audio", usb = "usb", microphone = "mic", mic_off = "mic_off",
  muted = "volume_off", apps = "apps", card = "memory", sound = "volume_up",
  check = "check", down = "expand_more", music = "music_note",
}

local tabs = {
  { id = "output", label = "Output", icon = icons.speaker },
  { id = "input", label = "Input", icon = icons.microphone },
  { id = "apps", label = "Apps", icon = icons.apps },
  { id = "devices", label = "Devices", icon = icons.card },
}

local open = state(false)
local tab = callia.keep("tab", "output")
local expanded = state(nil) -- The stream or card whose choices are open.

local function close() open.value = false end

-- Open a stream's or card's choices, or close them when they're open.
local function toggle(which)
  if expanded.value == which then expanded.value = nil else expanded.value = which end
end

-- What opened it, when it says: { x, y, width, height, right, bottom } in
-- the mixer's surface (what the bars leave of the output); the card grows
-- out of it and shrinks back into it, past the surface's edge into the
-- bar, fading as it goes so nothing lingers there.
local origin = nil

callia.on_message(function(what, which, x, y, w, h, right, bottom)
  if (what == "toggle" or what == "show") and not open.value then
    origin = x and { x = tonumber(x), y = tonumber(y), width = tonumber(w), height = tonumber(h),
                     right = tonumber(right), bottom = tonumber(bottom) } or nil
  end
  if what == "toggle" then
    open.value = not open.value
  elseif what == "show" then
    open.value = true
  elseif what == "hide" then
    close()
  end
  if which then tab.value = which end
  expanded.value = nil
end)

-- Pieces

local function label(text, size, color, weight)
  return Text { text, font = font .. (weight and (":" .. weight) or ""), size = size or 14, color = color or on_surface }
end

-- Text cut to a width, for names that run long.
local function clipped(text, w, size, color, weight)
  return Box { width = w, clip = true, align = "start", label(text, size, color, weight) }
end

-- A level slider: drag or scroll it. value 1 is 100%; the track shows up
-- to 100%, the number past it.
local function slider(id, value, muted, set, meter)
  local frac = math.max(0, math.min(1, value))
  local fill = muted and on_variant or primary
  return Box {
      id = id, width = slider_width, height = 20, cursor = "pointer", radius = style.round(10), -- For Tab's ring.
      on_drag = function(x) set(math.floor(x * 100 + 0.5) / 100) end,
      on_scroll = function(down) set(math.max(0, math.min(1, value - down * 0.05))) end,
      -- Tab to it, then Left and Right move this one (with nothing focused they're the volume).
      on_key = function(key)
        if key ~= "Left" and key ~= "Right" then return false end
        set(math.max(0, math.min(1, value + (key == "Right" and 0.05 or -0.05))))
        return true
      end,
      -- What's playing (or being heard) now: a thin line under the track.
      meter and Box {
        width = slider_width, height = 2, radius = style.round(1), align = "start", translate_y = 7,
        background = callia.alpha(theme.highlight, 0.18),
        Box { width = math.max(2, slider_width * meter), height = 2, radius = style.round(1), background = theme.highlight },
      } or nil,
      Box {
        width = slider_width, height = 6, radius = style.round(3), background = track, align = "start",
        Box { width = math.max(6, slider_width * frac), height = 6, radius = style.round(3), background = fill,
              animate = { width = quick, background = soft } },
      },
      Box {
        width = 16, height = 16, radius = style.round(8), background = fill,
        border = 3, border_color = surface,
        translate_x = slider_width * frac - slider_width / 2,
        hovered = { scale = 1.15 },
        animate = { translate_x = quick, scale = quick, background = soft },
      },
  }
end

local function percent(value, muted)
  return Row {
    width = percent_width, justify = "end",
    label(math.floor(value * 100 + 0.5) .. "%", 13, muted and on_variant or on_surface, "semibold"),
  }
end

-- A round badge with an icon: the primary colour when on, a click toggles.
local function badge_button(icon, on, click, image)
  return Box {
    width = badge, height = badge, radius = style.round(badge / 2),
    background = on and primary or container_high,
    hovered = { scale = 1.06 }, pressed = { scale = 0.94 },
    animate = { background = soft, scale = quick },
    on_click = click,
    image and Image { image, width = 24, height = 24 }
      or Icon { icon, size = 20, fill = on and 1 or 0, animate = { fill = style.soft },
                color = on and on_primary or on_surface },
  }
end

local function row(t)
  t.padding = t.padding or { 10, row_pad }
  t.radius = style.round(20)
  t.gap = 12
  t.background = t.background or clear
  t.animate = { background = soft }
  return Row(t)
end

local function empty(text, icon)
  return Column {
    id = "empty", padding = { 28, 0 }, gap = 8, align = "center",
    enter = { opacity = 0 },
    Icon { icon, size = 28, color = on_variant },
    label(text, 14, on_variant),
  }
end

-- Output and Input

local function device_row(kind, d)
  local is_input = kind == "input"
  local icon = icons[d.kind] or (is_input and icons.microphone or icons.speaker)
  if d.muted then icon = is_input and icons.mic_off or icons.muted end
  local name_width = slider_width + 12 + percent_width
  return row {
    id = kind .. d.id,
    background = d.default and callia.alpha(primary, 0.10) or clear,
    badge_button(icon, d.default and not d.muted, function() audio.set_mute(kind, d.id) end),
    Column {
      gap = 6,
      Row {
        gap = 8, cursor = "pointer",
        on_click = function() audio.set_default(kind, d.id) end,
        clipped(d.name, d.default and (name_width - 64) or name_width, 14,
                on_surface, "semibold"),
        d.default and Box {
          height = 18, padding = { 0, 7 }, radius = style.round(9), background = callia.alpha(primary, 0.18),
          label("Default", 11, primary, "semibold"),
        } or nil,
      },
      Row {
        gap = 12,
        slider(kind .. "level" .. d.id, d.volume, d.muted, function(v) audio.set_level(kind, d.id, v) end,
               d.meter and audio.meter(d.meter)),
        percent(d.volume, d.muted),
      },
    },
  }
end

local function devices(kind)
  local list = kind == "output" and audio.outputs() or audio.inputs()
  if #list == 0 then
    return empty(kind == "output" and "No outputs" or "No microphones",
                 kind == "output" and icons.speaker or icons.microphone)
  end
  local rows = {}
  for i, d in ipairs(list) do rows[i] = device_row(kind, d) end
  return List { gap = 4, rows }
end

-- Apps

local function output_name(id)
  for _, o in ipairs(audio.outputs()) do if o.id == id then return o.name end end
  return "Nowhere"
end

local function stream_row(s)
  local icon_path = s.icon and apps.icon(s.icon)
  local open_choice = expanded.value == "s" .. s.id
  local choices = nil
  if open_choice then
    local list = {}
    for _, o in ipairs(audio.outputs()) do
      local here = o.id == s.output
      list[#list + 1] = Row {
        id = "to" .. o.id, height = 32, padding = { 0, 12 }, gap = 8, radius = style.round(16),
        background = here and callia.alpha(primary, 0.16) or container,
        hovered = not here and { background = container_high } or nil,
        animate = { background = soft },
        on_click = function() audio.move_stream(s.id, o.id) expanded.value = nil end,
        Icon { here and icons.check or (icons[o.kind] or icons.speaker), size = 15,
               color = here and primary or on_variant },
        clipped(o.name, inner - 90, 13, on_surface, here and "semibold" or nil),
      }
    end
    choices = Column { id = "choices" .. s.id, gap = 4, padding = { 2, 0, 4, 52 },
                       enter = { opacity = 0, translate_y = -6 }, list }
  end
  return Column {
    id = "stream" .. s.id,
    row {
      badge_button(icons.music, not s.muted, function() audio.set_mute("stream", s.id) end, icon_path),
      Column {
        gap = 4,
        Row {
          width = column_width, gap = 8,
          clipped(s.app, column_width - 150, 14, on_surface, "semibold"),
          Spacer {},
          Row {
            height = 22, padding = { 0, 8 }, gap = 4, radius = style.round(11), background = container,
            hovered = { background = container_high }, animate = { background = soft },
            on_click = function() toggle("s" .. s.id) end,
            clipped(s.output and output_name(s.output) or "Nowhere", 100, 11, on_variant, "semibold"),
            Icon { icons.down, size = 13, color = on_variant, rotation = open_choice and 180 or 0,
                   animate = { rotation = quick } },
          },
        },
        s.title ~= "" and s.title ~= s.app and clipped(s.title, column_width, 12, on_variant) or false, -- false, not nil: a nil ends the list
        s.adjustable and Row {
          gap = 12,
          slider("streamlevel" .. s.id, s.volume, s.muted, function(v) audio.set_level("stream", s.id, v) end),
          percent(s.volume, s.muted),
        } or label("Its level is fixed", 12, on_variant),
      },
    },
    choices,
  }
end

local function streams()
  local list = audio.streams()
  if #list == 0 then return empty("Nothing is playing", icons.music) end
  local rows = {}
  for i, s in ipairs(list) do rows[i] = stream_row(s) end
  return List { gap = 4, rows }
end

-- Devices

local function profile_label(card)
  for _, p in ipairs(card.profiles) do if p.name == card.profile then return p.label end end
  return card.profile ~= "" and card.profile or "Off"
end

local function card_row(card)
  local open_choice = expanded.value == "c" .. card.id
  local choices = nil
  if open_choice then
    local list = {}
    for _, p in ipairs(card.profiles) do
      if p.available or p.name == card.profile then
        local here = p.name == card.profile
        list[#list + 1] = Row {
          id = "p" .. p.name, height = 32, padding = { 0, 12 }, gap = 8, radius = style.round(16),
          background = here and callia.alpha(primary, 0.16) or container,
          hovered = not here and { background = container_high } or nil,
          animate = { background = soft },
          on_click = function() audio.set_profile(card.id, p.name) expanded.value = nil end,
          Icon { icons.check, size = 15, color = here and primary or clear },
          clipped(p.label, inner - 90, 13, on_surface, here and "semibold" or nil),
        }
      end
    end
    choices = Column { id = "profiles" .. card.id, gap = 4, padding = { 2, 0, 4, 52 },
                       enter = { opacity = 0, translate_y = -6 }, list }
  end
  return Column {
    id = "card" .. card.id,
    row {
      cursor = "pointer",
      hovered = { background = layer_hover },
      on_click = function() toggle("c" .. card.id) end,
      badge_button(icons.card, card.profile ~= "off"),
      Column {
        gap = 3, grow = 1,
        clipped(card.name, inner - 2 * row_pad - badge - 48, 14, on_surface, "semibold"),
        clipped(profile_label(card), inner - 2 * row_pad - badge - 48, 12, on_variant),
      },
      Icon { icons.down, size = 18, color = on_variant, rotation = open_choice and 180 or 0,
             animate = { rotation = quick } },
    },
    choices,
  }
end

local function cards()
  local list = audio.cards()
  if #list == 0 then return empty("No sound cards", icons.card) end
  local rows = {}
  for i, c in ipairs(list) do rows[i] = card_row(c) end
  return List { gap = 4, rows }
end

-- The panel

local function tab_bar()
  local items = {}
  for i, t in ipairs(tabs) do
    local on = tab.value == t.id
    items[i] = Row {
      id = "tab" .. t.id, grow = 1, height = 34, radius = style.round(17), gap = 6, justify = "center",
      background = on and primary or clear,
      hovered = not on and { background = layer_hover } or nil,
      animate = { background = soft },
      on_click = function() tab.value = t.id expanded.value = nil end,
      Icon { t.icon, size = 15, fill = on and 1 or 0, animate = { fill = style.soft },
           color = on and on_primary or on_variant },
      label(t.label, 12, on and on_primary or on_variant, "semibold"),
    }
  end
  return Row { radius = style.round(21), padding = 4, gap = 2, background = container, items }
end

local function body()
  local content
  if tab.value == "output" then content = devices("output")
  elseif tab.value == "input" then content = devices("input")
  elseif tab.value == "apps" then content = streams()
  else content = cards() end
  return Scroll { id = "body" .. tab.value, max_height = 440, enter = { opacity = 0 }, content }
end

local function header()
  local out = audio.output
  return Row {
    gap = 10, padding = { 2, 4, 0, 4 },
    Icon { icons.sound, size = 20, color = primary },
    label("Sound", 17, on_surface, "bold"),
    Spacer {},
    out.present and label(out.muted and "Muted" or (math.floor((out.volume or 0) * 100 + 0.5) .. "%"), 13,
                          on_variant, "semibold") or nil,
  }
end

local function on_key(key, mods)
  if key == "Escape" then close() return true end
  local n = tonumber(key)
  if n and tabs[n] then tab.value = tabs[n].id expanded.value = nil return true end
  if key == "Tab" then
    local at = 1
    for i, t in ipairs(tabs) do if t.id == tab.value then at = i end end
    at = (at + (mods.shift and -2 or 0)) % #tabs + 1
    tab.value = tabs[at].id
    expanded.value = nil
    return true
  end
  if key == "Left" or key == "Right" then
    audio.change_volume(key == "Right" and 0.05 or -0.05)
    return true
  end
  if key == "m" then audio.toggle_muted() return true end
  return false
end

local function from_origin(leaving)
  local floating = compositor.mode() == "floating"
  if style.reduced_motion then return { opacity = 0 } end
  local o = origin
  if not o then
    return { opacity = 0, scale = 0.9, translate_y = floating and 12 or -12 }
  end
  -- The card's right edge is 6 from the output's, its bottom (floating) or
  -- top 6 from that edge: move its corner onto the chip's.
  return {
    width = o.width, height = o.height, radius = o.height / 2, opacity = leaving and 0 or nil,
    translate_x = 6 - o.right,
    translate_y = floating and (6 - o.bottom) or (o.y - 6),
  }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = 0, -- Below the bar, which stays clickable; the bar closes it.
  output = "focused",
  keyboard = "on_demand", -- Keys go to it once it's clicked; typing elsewhere goes on.
  namespace = "callia-mixer",
  visible = function() return open.value end,
  on_key = on_key,

  -- Anywhere but the card closes it; nothing is dimmed.
  Column {
    self = "stretch", align = "end",
    -- Under the bar at the top, or over the taskbar at the bottom (livia, floating).
    justify = function() return compositor.mode() == "floating" and "end" or "start" end,
    padding = function() return compositor.mode() == "floating" and { 0, 6, 6, 0 } or { 6, 6, 0, 0 } end,
    on_click = close,
    cursor = "default",
    Column {
      id = "card",
      width = width, padding = pad, gap = 14, radius = style.round(28),
      background = surface,
      border = 1, border_color = style.outline,
      shadow = style.shadow_high,
      clip = true,
      on_click = function() end, -- Clicks on the card stay on it.
      -- Grows out of the chip that opened it and shrinks back into it
      -- (Material's container transform); from the bar's corner when it
      -- wasn't a chip; a fade with reduced motion.
      origin_x = 1, origin_y = function() return compositor.mode() == "floating" and 1 or 0 end,
      enter = function() return from_origin() end,
      exit = function() return from_origin(true) end,
      animate = {
        -- Going out it fades, gone by the time it's small; coming in from
        -- a chip it's opaque from the start.
        opacity = ease { duration = 0.22, curve = "in" },
        scale = style.slide, translate_x = style.slide, translate_y = style.slide,
        width = style.slide, height = style.slide, radius = style.slide,
      },
      -- The content at its own width, so it doesn't reflow as the card grows:
      -- the card clips it, and it fades in.
      Column {
        width = width - 2 * pad, gap = 14,
        enter = { opacity = 0 }, exit = { opacity = 0 },
        animate = { opacity = ease { duration = 0.18, curve = "out" } },
        header,
        tab_bar,
        body,
      },
    },
  },
}
