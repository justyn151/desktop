-- The window switcher: Alt + Tab. A card for each window, the most recently
-- used first, each with a live thumbnail of the window, its icon and its
-- title. livia's bindings send `callia msg switcher next` (Alt + Tab) and
-- `previous` (Alt + Shift + Tab): the first opens it on the window used
-- before this one, the rest move along. Letting go of Alt switches to the
-- one picked; Escape stays; a click picks one; Left and Right move too.
--
-- Thumbnails come from the compositor (livia's toplevel capture); without
-- them the cards show the app's icon.

local font = style.font
local surface = style.surface
local container = style.container
local on_surface = style.on_surface
local on_variant = style.on_variant
local primary = style.primary
local clear = style.clear

local card_width = 232
local thumb_width, thumb_height = card_width - 16, 136
local per_row = 5

local icons = { window = "\u{f05b2}", close = "\u{f0156}" }

local open = state(false)
local order = state({})   -- The window ids when it opened, most recent first.
local selected = state(1)

local function by_id()
  local windows = {}
  for _, w in ipairs(compositor.windows()) do windows[w.id] = w end
  return windows
end

-- The windows still open, in the order taken when it opened.
local function listed()
  local windows, list = by_id(), {}
  for _, id in ipairs(order.value) do
    if windows[id] then list[#list + 1] = windows[id] end
  end
  return list
end

-- The selection, kept to the windows still open as some close.
local function chosen_index(count)
  return math.max(1, math.min(selected.value, count))
end

local function capture_all()
  for _, id in ipairs(order.value) do compositor.capture(id) end
end

local function close()
  if not open.value then return end
  open.value = false
  compositor.release_captures()
end

local function commit()
  local list = listed()
  local w = list[chosen_index(#list)]
  close()
  if w then compositor.focus(w.id) end
end

local function move(by)
  local count = #listed()
  if count == 0 then return end
  selected.value = (chosen_index(count) - 1 + by) % count + 1
end

local function start(by)
  local windows = compositor.windows()
  if #windows == 0 then return end
  table.sort(windows, function(a, b) return a.recent > b.recent end)
  local ids = {}
  for i, w in ipairs(windows) do ids[i] = w.id end
  order.value = ids
  -- Next: the window before this one (or this, alone); previous: the last.
  selected.value = by > 0 and math.min(2, #ids) or #ids
  open.value = true
  capture_all()
end

callia.on_message(function(what)
  if what == "next" or what == "previous" then
    local by = what == "next" and 1 or -1
    if open.value then move(by) else start(by) end
  elseif what == "close" then
    close()
  else
    error("switcher takes next, previous or close, not " .. tostring(what))
  end
end)

-- While it's open the thumbnails stay live.
callia.every(0.5, function()
  if open.value then capture_all() end
end)

local function thumbnail(w)
  local app = apps.for_window(w.app_id)
  if w.thumbnail then
    return Image { w.thumbnail, width = thumb_width, height = thumb_height, fit = "contain",
                   opacity = w.minimized and 0.6 or 1 }
  end
  -- No capture (yet): the app's icon, large.
  return Box {
    width = thumb_width, height = thumb_height, justify = "center", align = "center",
    app and app.icon and Image { app.icon, width = 56, height = 56, fit = "contain" }
      or Icon { icons.window, size = 44, color = on_variant },
  }
end

-- Closes the window; the switcher stays open on the others.
local function close_window(w)
  compositor.close(w.id)
end

local function card(w, i, count)
  local app = apps.for_window(w.app_id)
  local title = w.title ~= "" and w.title or (app and app.name) or w.app_id
  local chosen = i == chosen_index(count)
  -- Fades between versions of one colour: from clear (transparent white)
  -- a dark colour would pass through grey and flash.
  local fill = chosen and callia.alpha(primary, 0.16) or callia.alpha(container, 0)
  return Column {
    id = "w" .. w.id,
    width = card_width, padding = 8, gap = 8, radius = style.round(20),
    background = fill,
    border = 2, border_color = chosen and primary or callia.alpha(primary, 0),
    hovered = not chosen and { background = container } or nil,
    pressed = { scale = 0.97 },
    cursor = "pointer",
    animate = { background = style.soft, border_color = style.soft, scale = style.quick },
    on_click = function() selected.value = i commit() end,
    Row {
      gap = 8, align = "center", height = 22, padding = { 0, 4 },
      app and app.icon and Image { app.icon, width = 18, height = 18, fit = "contain" }
        or Icon { icons.window, size = 16, color = on_variant },
      Text { title, font = font .. (chosen and ":semibold" or ""), size = 13,
             color = chosen and on_surface or on_variant,
             max_width = card_width - 80, wrap = true, max_lines = 1 },
      Spacer { grow = 1 },
      Box {
        id = "close" .. w.id,
        width = 24, height = 24, radius = style.round(12), justify = "center", align = "center",
        background = callia.alpha(style.danger, 0),
        hovered = { background = style.danger },
        pressed = { scale = 0.9 },
        animate = { background = style.soft, scale = style.quick },
        cursor = "pointer",
        on_click = function() close_window(w) end,
        Icon { icons.close, size = 14, color = on_variant },
      },
    },
    Box {
      width = thumb_width, height = thumb_height, radius = style.round(12), clip = true,
      background = "#00000033", justify = "center", align = "center",
      thumbnail(w),
    },
  }
end

local function rows()
  local list, out, row = listed(), {}, nil
  for i, w in ipairs(list) do
    if (i - 1) % per_row == 0 then
      row = { gap = 6, align = "start" }
      out[#out + 1] = row
    end
    row[#row + 1] = card(w, i, #list)
  end
  for i, r in ipairs(out) do out[i] = Row(r) end
  return out
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = -1,
  output = "focused",
  keyboard = "exclusive",
  namespace = "callia-switcher",
  -- Hidden once every window in it has closed (its × buttons).
  visible = function() return open.value and #listed() > 0 end,
  -- Alt let go: switch. Sent on getting the keyboard too, so a quick tap
  -- that let go before it showed switches at once.
  on_mods = function(mods)
    if open.value and not mods.alt then commit() end
  end,
  on_key = function(key, mods)
    if key == "Escape" then close() return true end
    if key == "Return" or key == "KP_Enter" then commit() return true end
    if key == "Right" or (key == "Tab" and not mods.shift) then move(1) return true end
    if key == "Left" or key == "ISO_Left_Tab" or (key == "Tab" and mods.shift) then move(-1) return true end
    return true
  end,

  Box {
    id = "scrim",
    self = "stretch",
    background = "#00000040",
    enter = { opacity = 0 }, exit = { opacity = 0 },
    animate = { opacity = ease { duration = 0.16 } },
  },

  Column {
    self = "stretch", align = "center", justify = "center",
    on_click = close,
    cursor = "default",
    Column {
      id = "panel",
      on_click = function() end,
      cursor = "default",
      padding = 12, gap = 6, radius = style.round(28),
      background = surface,
      border = 1, border_color = style.outline,
      shadow = style.shadow_high,
      enter = { opacity = 0, scale = 0.96 },
      exit = { opacity = 0, scale = 0.98 },
      animate = { opacity = ease { duration = 0.14, curve = "out" }, scale = spring { stiffness = 420, damping = 32 } },
      rows,
    },
  },
}
