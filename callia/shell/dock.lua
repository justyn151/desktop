-- The dock: under livia in floating mode, the launcher's button, the apps
-- you pinned and the apps running, along an edge of the screen. Tiling has
-- no dock; the bar is the same in both modes.
-- Save this file and callia redraws it; every colour follows the wallpaper.
--
--   the launcher's button   opens the launcher (Super+D), which opens from it
--   pinned apps             in their order, whether they run or not
--   running apps            the rest, after a divider, as they opened
--
-- An app is one button whatever its windows: a dot under it per window, the
-- focused one long. Click to focus it; again to go to its next window; on
-- its only window, focused, to minimize it. Middle-click for a new window.
-- Right-click for New window, Pin or Unpin, a window rule for the app, and Close. Drag an app from the
-- launcher onto the dock to pin it.

-- callia.conf's [dock] (Settings, Bar and dock):
local conf = require "conf"
local ui = require "ui"
local player = require "player"
local edge = conf.get("dock", "edge", "bottom")            -- bottom, left or right.
local shape = conf.get("dock", "shape", "pill")            -- pill: sized to what's in it; full: the whole edge.
local align = conf.get("dock", "align", "center")          -- The pill along the edge: start, center or end.
local showing = conf.get("dock", "show", "always")         -- always (windows keep clear of it), covered
                                                           -- (hides while a window is over it) or auto
                                                           -- (hidden until the pointer touches the edge).
local icon_size = math.max(24, math.min(64, conf.get("dock", "icon_size", 36)))
local titles = conf.get("dock", "titles", false)           -- Each running app's title beside its icon.
local gap = math.max(0, math.min(48, conf.get("dock", "gap", 8))) -- From the edge, for the pill.
local indicator = conf.get("dock", "indicator", "dots")    -- A running app's windows: dots or a line.
-- How much the icon under the pointer grows, as a lens, the ones near it
-- less (1: none). Off with titles, which make the buttons uneven.
local magnify = math.max(1, math.min(2, conf.get("dock", "magnify", 1.5)))

if edge ~= "left" and edge ~= "right" then edge = "bottom" end
if shape ~= "full" then shape = "pill" end
if align ~= "start" and align ~= "end" then align = "center" end
if showing ~= "covered" and showing ~= "auto" then showing = "always" end
if titles or style.reduced_motion then magnify = 1 end
local side = edge ~= "bottom"         -- A column along a side.
local full = shape == "full"
local margin = full and 0 or gap
local button = icon_size + 16
local pad = 6
local thickness = button + 2 * pad
local shadow_room = full and 0 or 10  -- The shadow beyond the dock, inside the surface.
-- Full width: flush with the edge, solid, its inner corners curving into
-- the screen's sides as the latched bar's do ([dock] fillet, their radius).
local fillet = full and math.max(4, math.min(48, conf.get("dock", "fillet", 14))) or 0
-- The way into the screen, for tooltips and the menu's side.
local inward = edge == "bottom" and "above" or edge == "left" and "right" or "left"

local quick, soft = style.quick, style.soft

-- The lens: the pointer along the edge (nil off the dock). An app's button
-- grows by its distance from the pointer, measured from where the buttons
-- sit at rest, so the growing never moves what it's measured from.
local lens = state(nil)
local lens_reach = button * 2.6
local function growth(center)
  local p = lens.value
  if magnify <= 1 or not p or not center then return 1 end
  local d = math.abs(p - center) / lens_reach
  if d >= 1 then return 1 end
  return 1 + (magnify - 1) * (0.5 + 0.5 * math.cos(math.pi * d))
end
local rise = magnify > 1 and math.ceil(icon_size * (magnify - 1)) + 6 or 0 -- Room above the dock for it.
local layer_hover = style.hover(style.surface, style.on_surface)

local function floating() return compositor.mode() == "floating" end

-- A pinned folder: a path, ~ for home; it opens as a stack of its newest files.
local home = os.getenv("HOME") or ""
local function is_folder(id) return id:sub(1, 1) == "/" or id:sub(1, 1) == "~" end
local function expand(path) return (path:gsub("^~", home)) end

-- Pinned apps: desktop IDs, in order (`[dock] pinned`, separated by spaces).
local pinned = {}
for id in conf.get("dock", "pinned", ""):gmatch("%S+") do pinned[#pinned + 1] = id end

local function save_pins()
  if conf.path then conf.set(conf.path, "dock", "pinned", table.concat(pinned, " ")) end
end

local function pin_index(id)
  for i, p in ipairs(pinned) do
    if p:lower() == id:lower() then return i end
  end
end

local function pin(id)
  if id and not pin_index(id) then pinned[#pinned + 1] = id save_pins() end
end

local function unpin(id)
  local i = id and pin_index(id)
  if i then table.remove(pinned, i) save_pins() end
  return i
end

-- Unpinned from its menu: the snackbar offers it back, to the same place.
local function unpin_undoable(id, name)
  local i = unpin(id)
  if i then
    callia.send("snackbar", "show", "dock", i .. " " .. id, "Unpinned " .. (name or id), "keep_off", "Undo")
  end
end

local reorder
-- While the bar is being arranged (its edit mode), so is the dock: its
-- pinned apps drag into another order, which is saved when one is let go.
local arranging = callia.keep("arranging", false)
local order = state(0)        -- Changes as a drag reorders the pins.
local pin_drag = state(nil)   -- { key, offset_x, offset_y }

-- `callia msg dock pin firefox`, and the launcher when an app is dropped here.
callia.on_message(function(what, id)
  if what == "pin" then pin(id) elseif what == "unpin" then unpin(id)
  elseif what == "undo" then
    -- The snackbar's Undo: "place id", back where it was.
    local at, back = (id or ""):match("^(%d+) (.+)$")
    if back and not pin_index(back) then
      table.insert(pinned, math.min(tonumber(at), #pinned + 1), back)
      save_pins()
      order.value = order.value + 1
    end
  elseif what == "edit" then arranging.value = true
  elseif what == "done" then arranging.value, pin_drag.value = false, nil
  end
end)

-- The apps: each pinned one, then the running ones that aren't, each with
-- its windows in the order they opened.
local function groups()
  local _ = order.value -- A reorder builds it again.
  local list, by_key = {}, {}
  for _, id in ipairs(pinned) do
    local app = not is_folder(id) and apps.app(id)
    if is_folder(id) then
      local g = { key = id, folder = expand(id), name = id:match("([^/]+)/?$") or id, pinned = true, windows = {} }
      list[#list + 1], by_key[g.key] = g, g
    elseif app then
      local g = { key = id:lower(), desktop = app.desktop, name = app.name, icon = app.icon, pinned = true, windows = {} }
      list[#list + 1], by_key[g.key] = g, g
    end
  end
  local first_running = #list + 1
  for _, w in ipairs(compositor.windows()) do
    local app = apps.for_window(w.app_id)
    local key = app and app.desktop and app.desktop:lower() or ("window:" .. (w.app_id ~= "" and w.app_id or w.id))
    local g = by_key[key]
    if not g then
      g = { key = key, desktop = app and app.desktop, name = app and app.name or (w.title ~= "" and w.title or w.app_id),
            icon = app and app.icon, windows = {} }
      list[#list + 1], by_key[key] = g, g
    end
    g.windows[#g.windows + 1] = w
  end
  return list, first_running
end

-- Launching and wanting attention: the app's icon hops (or wiggles) while
-- it starts, until a new window of it opens or 6 s pass, and three times
-- when a window of it turns urgent. [dock] bounce = hop, wiggle or off.
local bounce = conf.get("dock", "bounce", "hop")
if bounce ~= "wiggle" and bounce ~= "off" then bounce = "hop" end
if style.reduced_motion then bounce = "off" end
local launching = {}   -- key -> { windows it had, ticks left }
local urgent_hops = {} -- window id -> hops it has had
local hopping = state({}) -- The keys up (or turned) this tick.
local tick = 0

local function launch(g)
  if g.desktop then apps.launch(g.desktop) end
  if bounce ~= "off" then launching[g.key] = { #g.windows, 6 / 0.26 } end
end

if bounce ~= "off" then
  callia.every(0.26, function()
    tick = tick + 1
    local up, any = {}, false
    local list = groups()
    for _, g in ipairs(list) do
      local l = launching[g.key]
      if l then
        l[2] = l[2] - 1
        if #g.windows > l[1] or l[2] <= 0 then launching[g.key] = nil else up[g.key], any = true, true end
      end
      for _, w in ipairs(g.windows) do
        if w.urgent then
          local n = urgent_hops[w.id] or 0
          if n < 6 then urgent_hops[w.id], up[g.key], any = n + 1, true, true end
        else
          urgent_hops[w.id] = nil
        end
      end
    end
    -- Up on one tick, down on the next.
    if tick % 2 == 1 or not any then up = {} end
    local was = hopping.value
    if next(up) or next(was) then hopping.value = up end
  end)
end

-- A click: focus the app's most recent window; on the app already focused,
-- its next window, or minimize its only one.
local function activate(g)
  local ws = g.windows
  if #ws == 0 then launch(g) return end
  for i, w in ipairs(ws) do
    if w.focused and not w.minimized then
      if #ws > 1 then compositor.focus(ws[i % #ws + 1].id) else compositor.minimize(w.id) end
      return
    end
  end
  local best = ws[1]
  for _, w in ipairs(ws) do
    if (w.recent or 0) > (best.recent or 0) then best = w end
  end
  compositor.focus(best.id)
end

-- Showing and hiding.
local inside = state(false)   -- The pointer is on the dock.
local peek = state(false)     -- The edge was touched: shown until the pointer leaves.
local menu_open = state(false)
local menu_for = state(nil)   -- The app the menu is for; nil for the dock's own.
local preview = state(nil)    -- The app whose window previews are shown, by key.
local leave_timer

local function shown()
  -- A preview open (the pointer on it, off the dock) holds it up too.
  if showing == "always" or menu_open.value or inside.value or peek.value or arranging.value
     or preview.value then return true end
  if showing == "covered" then return not screen.covered end
  return false
end

local function on_hover(now_inside)
  if leave_timer then leave_timer:stop() leave_timer = nil end
  if now_inside then
    inside.value = true
  else
    -- A moment's grace, so crossing the edge of it doesn't hide it.
    leave_timer = callia.after(0.5, function()
      leave_timer = nil
      inside.value, peek.value = false, false
    end)
  end
end

-- The window dots: one per window (four at most), the focused one long,
-- minimized ones faint; or one line under a running app.
local function marks(g)
  local ws = g.windows
  if #ws == 0 then return nil end
  local focused = false
  for _, w in ipairs(ws) do if w.focused and not w.minimized then focused = true end end
  local Line = side and Column or Row
  local list = { gap = 3, align = "center" }
  local function mark(id, long, color)
    local along, across = long and 12 or 4, 4
    list[#list + 1] = Box {
      id = id, radius = style.round(2), background = color,
      width = side and across or along, height = side and along or across,
      enter = { opacity = 0, scale = 0 },
      animate = { width = style.slide, height = style.slide, background = soft, opacity = soft, scale = quick },
    }
  end
  if indicator == "line" then
    mark(g.key .. ":line", focused, focused and style.primary or callia.alpha(style.on_surface, 0.5))
    list[1].width = side and 4 or (focused and 18 or 10)
    list[1].height = side and (focused and 18 or 10) or 4
  else
    for i = 1, math.min(#ws, 4) do
      local w = ws[i]
      local color = w.urgent and style.danger or (w.focused and not w.minimized) and style.primary
        or callia.alpha(style.on_surface, w.minimized and 0.25 or 0.55)
      mark(g.key .. ":dot" .. w.id, w.focused and not w.minimized, color)
    end
  end
  return Line(list)
end

-- An app's button: its icon in a rounded square that rounds further on
-- hover; the focused app's container travels from button to button.
-- A pinned app dragged along the dock: it takes the place of the one the
-- pointer passes, live; let go, the order is saved.
reorder = function(key, fx, fy, phase, sx, sy)
  if phase == "start" then
    local b = callia.bounds("app:" .. key)
    if not b then return end
    pin_drag.value = { key = key, offset_x = b.x + fx * b.width - sx, offset_y = b.y + fy * b.height - sy }
    return
  end
  local d = pin_drag.value
  if not d or d.key ~= key then return end
  if phase == "end" then
    pin_drag.value = nil
    save_pins()
    return
  end
  local p = side and (sy + d.offset_y) or (sx + d.offset_x)
  local from = pin_index(key)
  if not from then return end
  local to = 1
  for i, id in ipairs(pinned) do
    local b = callia.bounds("app:" .. id:lower())
    if b and i ~= from then
      local mid = side and (b.y + b.height / 2) or (b.x + b.width / 2)
      if p > mid then to = to + 1 end
    end
  end
  if to ~= from then
    table.insert(pinned, to, table.remove(pinned, from))
    order.value = order.value + 1
  end
end

-- Previews: resting on a running app for a moment opens its windows as
-- live thumbnails beside the dock (none while sweeping across it); moving
-- to another app's button shows its at once. A click on one focuses it.
-- [dock] previews = false leaves only the tooltip.
local previews = conf.get("dock", "previews", true) and compositor.can_capture()
local preview_timer
local function preview_stop() if preview_timer then preview_timer:stop() preview_timer = nil end end
local function capture(key)
  for _, g in ipairs(groups()) do
    if g.key == key then for _, w in ipairs(g.windows) do compositor.capture(w.id) end end
  end
end
local function preview_hover(key)
  return function(inside)
    preview_stop()
    if inside then
      if preview.value ~= key then
        preview_timer = callia.after(preview.value and 0.01 or 0.07, function()
          preview_timer = nil
          preview.value = key
          capture(key)
        end)
      end
    else
      preview_timer = callia.after(0.25, function()
        preview_timer = nil
        preview.value = nil
        compositor.release_captures()
      end)
    end
  end
end
local function preview_close()
  preview_stop()
  if preview.value then preview.value = nil compositor.release_captures() end
end
-- While one is shown its thumbnails stay live.
if previews then
  callia.every(0.5, function() if preview.value then capture(preview.value) end end)
end

local thumb_w, thumb_h = 208, 130
local function preview_card(w, app)
  local title = w.title ~= "" and w.title or (app and app.name) or ""
  return Column {
    id = "preview:" .. w.id, width = thumb_w + 12, padding = 6, gap = 6, radius = style.round(18),
    background = w.focused and style.secondary_container or style.clear,
    hovered = { background = style.hover(w.focused and style.secondary_container or style.surface, style.on_surface) },
    pressed = { scale = 0.97 }, cursor = "pointer",
    animate = { background = soft, scale = quick },
    on_click = function(b)
      if b == "middle" then compositor.close(w.id) return end
      preview_close()
      if w.minimized then compositor.restore(w.id) end
      compositor.focus(w.id)
    end,
    Box { width = thumb_w, height = thumb_h, radius = style.round(12), clip = true, justify = "center", align = "center",
          background = style.container,
          w.thumbnail and Image { w.thumbnail, width = thumb_w, height = thumb_h, fit = "contain",
                                  opacity = w.minimized and 0.6 or 1 }
            or (app and app.icon and Image { app.icon, width = 48, height = 48, fit = "contain" })
            or Icon { "select_window", size = 40, color = style.on_variant } },
    Row { gap = 4, align = "center", padding = { 0, 4 },
          ui.text(title, { size = 12, weight = w.focused and "semibold" or nil, grow = 1, max_width = thumb_w - 36,
                           wrap = true, max_lines = 1,
                           color = w.focused and style.on_secondary_container or style.on_surface }),
          ui.icon_button { "close", size = 28, id = "preview:close:" .. w.id,
                           on_click = function() compositor.close(w.id) end } },
  }
end

local function preview_popup(g)
  if not previews or preview.value ~= g.key or #g.windows == 0 or arranging.value then return nil end
  local app = g.desktop and apps.app(g.desktop)
  local list = { gap = 4, padding = 6 }
  for _, w in ipairs(g.windows) do list[#list + 1] = preview_card(w, app) end
  return Popup { passive = true, hover = true, place = inward, offset = 10, along = "center",
    Box { id = "preview", radius = style.round(26), background = style.surface, shadow = style.shadow_high,
          on_hover = preview_hover(g.key),
          enter = { opacity = 0, scale = 0.94 }, exit = { opacity = 0, scale = 0.96 },
          animate = { opacity = soft, scale = style.slide },
          (side and Column or Row)(list) } }
end

local function app_button(g, center)
  local f = growth(center)
  local hop = hopping.value[g.key] and bounce == "hop" and icon_size * 0.35 or 0
  local turn = hopping.value[g.key] and bounce == "wiggle" and 10 or 0
  local focused, urgent, all_minimized = false, false, #g.windows > 0
  for _, w in ipairs(g.windows) do
    if w.focused and not w.minimized then focused = true end
    if w.urgent then urgent = true end
    if not w.minimized then all_minimized = false end
  end
  local tip = ui.tip(g.name, { key = "dock:" .. g.key, place = inward })
  local title = titles and not side and #g.windows > 0 and (g.windows[1].title ~= "" and g.windows[1].title or g.name)
  local radius = style.round(button * 0.32)
  -- The marks sit between the icon and the edge.
  local mark_place = edge == "bottom" and { self = "stretch", justify = "end", align = "center", padding = { 0, 0, 3, 0 } }
    or edge == "left" and { self = "stretch", justify = "start", align = "center", padding = { 0, 0, 0, 3 } }
    or { self = "stretch", justify = "end", align = "center", padding = { 0, 3, 0, 0 } }
  local m = marks(g)
  local marks_box
  if m then
    mark_place.id = g.key .. ":marks"
    mark_place[1] = m
    marks_box = (side and Row or Column)(mark_place)
  end
  local moving = g.pinned and arranging.value
  local dragged = moving and pin_drag.value and pin_drag.value.key == g.key
  return Box {
    id = "app:" .. g.key,
    -- A running app's preview takes the tooltip's place.
    on_hover = (previews and #g.windows > 0) and function(inside)
      preview_hover(g.key)(inside)
    end or function(inside)
      tip.on_hover(inside)
      if inside and previews then preview_hover(nil)(false) end
    end,
    on_drag = moving and function(fx, fy, phase, sx, sy) reorder(g.key, fx, fy, phase, sx, sy) end or nil,
    scale = dragged and 1.12 or nil, opacity = moving and not dragged and 0.85 or nil,
    height = not side and button or (f > 1 and button * f or button),
    width = not title and (side and button or button * f) or nil,
    radius = radius,
    background = moving and callia.alpha(style.primary, dragged and 0.3 or 0.12)
      or urgent and style.danger_container or style.clear,
    hovered = not moving and not focused and not urgent and { background = layer_hover, radius = style.round(button / 2) } or nil,
    pressed = style.squeeze(button * 0.32, 0.92),
    enter = { opacity = 0, scale = 0.6 },
    exit = { opacity = 0, scale = 0.6 },
    animate = { radius = quick, background = soft, scale = quick, opacity = soft, width = quick, height = quick,
                position = style.slide },
    cursor = moving and "grab" or "pointer",
    on_click = function(b)
      tip.hide()
      preview_close()
      if moving then return end
      if b == "middle" then launch(g)
      elseif b == "right" then menu_for.value, menu_open.value = g, true
      else activate(g) end
    end,
    focused and not urgent and ui.indicator("dock:focus", radius, style.secondary_container) or nil,
    Row {
      id = "app:" .. g.key .. ":content", padding = { 0, title and 12 or 0 }, gap = 10, align = "center",
      justify = "center", self = "stretch",
      g.icon and Image { g.icon, width = icon_size, height = icon_size, fit = "contain",
                         opacity = all_minimized and 0.6 or 1,
                         -- Grown, it rises off the edge, into the room above the dock.
                         scale = f, rotation = turn,
                         translate_x = edge == "left" and icon_size * (f - 1) / 2 + hop
                           or edge == "right" and -(icon_size * (f - 1) / 2 + hop) or 0,
                         translate_y = edge == "bottom" and -(icon_size * (f - 1) / 2 + hop) or 0,
                         animate = { opacity = soft, scale = quick, translate_x = quick, translate_y = quick,
                                     rotation = quick } }
        or Icon { "select_window", size = icon_size * 0.8,
                  color = focused and style.on_secondary_container or style.on_surface },
      title and ui.text(title, { size = 13, weight = focused and "semibold" or nil, max_width = 160, wrap = true,
                                 max_lines = 1,
                                 color = focused and style.on_secondary_container or style.on_surface }) or nil,
    },
    marks_box,
    tip.popup,
    preview_popup(g),
  }
end

-- Stacks: a pinned folder's button opens its newest files as a grid beside
-- the dock (images as themselves); a click opens one, and the folder
-- itself is a button away. Read when it opens.
local stack = state(nil)       -- The folder's key, while its stack is open.
local stack_files = state({})  -- { name, kind ("f" or "d") }, newest first.
local stack_open = state(false)
local function quote(path) return "'" .. path:gsub("'", "'\\''") .. "'" end
local function open_stack(g)
  if stack.value == g.key and stack_open.value then stack_open.value = false return end
  stack.value, stack_files.value, stack_open.value = g.key, {}, true
  exec.run("find " .. quote(g.folder) .. " -mindepth 1 -maxdepth 1 -not -name '.*' -printf '%T@\\t%y\\t%f\\n'"
           .. " 2>/dev/null | sort -rn | head -n 12", function(out)
    local list = {}
    for kind, name in (out or ""):gmatch("[%d.]+\t(%a)\t([^\n]+)") do list[#list + 1] = { name, kind } end
    if stack.value == g.key then stack_files.value = list end
  end)
end
local images = { png = true, jpg = true, jpeg = true, webp = true, gif = true, svg = true, avif = true }
local kinds = {
  { "^pdf$", "picture_as_pdf" }, { "^mp[34]$", "movie" }, { "^mkv$", "movie" }, { "^webm$", "movie" },
  { "^flac$", "music_note" }, { "^ogg$", "music_note" }, { "^opus$", "music_note" }, { "^wav$", "music_note" },
  { "^zip$", "folder_zip" }, { "^tar", "folder_zip" }, { "^gz$", "folder_zip" }, { "^7z$", "folder_zip" },
  { "^txt$", "description" }, { "^md$", "description" }, { "^docx?$", "description" }, { "^odt$", "description" },
}
local function file_icon(name, kind)
  if kind == "d" then return "folder" end
  local ext = (name:match("%.([^.]+)$") or ""):lower()
  for _, k in ipairs(kinds) do if ext:find(k[1]) then return k[2] end end
  return "draft"
end

local function stack_popup(g)
  if stack.value ~= g.key or not stack_open.value then return nil end
  local grid = { gap = 6 }
  for i, f in ipairs(stack_files.value) do
    if (i - 1) % 4 == 0 then grid[#grid + 1] = { gap = 6 } end
    local row = grid[#grid]
    local path = g.folder .. "/" .. f[1]
    local ext = (f[1]:match("%.([^.]+)$") or ""):lower()
    row[#row + 1] = Column {
      id = "stack:" .. f[1], width = 92, padding = 6, gap = 4, align = "center", radius = style.round(14),
      hovered = { background = layer_hover }, pressed = { scale = 0.95 }, cursor = "pointer",
      animate = { background = soft, scale = quick },
      on_click = function() stack_open.value = false exec.run("xdg-open " .. quote(path)) end,
      Box { width = 64, height = 64, radius = style.round(12), clip = true, justify = "center", align = "center",
            background = f[2] ~= "d" and images[ext] and style.container or style.clear,
            (f[2] ~= "d" and images[ext]) and Image { path, width = 64, height = 64, fit = "cover" }
              or Icon { file_icon(f[1], f[2]), size = 40, fill = 1,
                        color = f[2] == "d" and style.primary or style.on_variant } },
      ui.text(f[1], { size = 11, max_width = 80, wrap = true, max_lines = 2, align = "center" }),
    }
  end
  return Popup { place = inward, offset = 10, on_close = function() stack_open.value = false end,
    Column { id = "stack", padding = 14, gap = 10, radius = style.round(26), background = style.surface,
             shadow = style.shadow_high, enter = { opacity = 0, scale = 0.94 }, exit = { opacity = 0, scale = 0.96 },
             animate = { opacity = soft, scale = style.slide },
      Row { gap = 8, align = "center",
            ui.text(g.name, { size = 15, weight = "bold", grow = 1 }),
            ui.button { "Open folder", size = "small", kind = "tonal", icon = "folder_open",
                        on_click = function() stack_open.value = false exec.run("xdg-open " .. quote(g.folder)) end } },
      #stack_files.value == 0 and ui.text("Nothing here", { size = 13, color = style.on_variant }) or (function()
        for i, r in ipairs(grid) do grid[i] = Row(r) end
        return Column(grid)
      end)() } }
end

local function folder_button(g, center)
  local f = growth(center)
  local tip = ui.tip(g.name, { key = "dock:" .. g.key, place = inward })
  local open_now = stack.value == g.key and stack_open.value
  return Box {
    id = "app:" .. g.key, on_hover = tip.on_hover,
    height = not side and button or button * f, width = side and button or button * f,
    radius = style.round(button * 0.32), justify = "center", align = "center", cursor = "pointer",
    background = open_now and style.secondary_container or style.clear,
    hovered = not open_now and { background = layer_hover, radius = style.round(button / 2) } or nil,
    pressed = style.squeeze(button * 0.32, 0.92),
    enter = { opacity = 0, scale = 0.6 }, exit = { opacity = 0, scale = 0.6 },
    animate = { radius = quick, background = soft, scale = quick, opacity = soft, width = quick, height = quick,
                position = style.slide },
    on_click = function(b)
      tip.hide()
      if b == "right" then menu_for.value, menu_open.value = g, true else open_stack(g) end
    end,
    Icon { "folder", size = icon_size * 0.9, fill = 1, scale = f,
           translate_y = edge == "bottom" and -icon_size * (f - 1) / 2 or 0,
           translate_x = edge == "left" and icon_size * (f - 1) / 2 or edge == "right" and -icon_size * (f - 1) / 2 or 0,
           color = open_now and style.on_secondary_container or style.primary,
           animate = { scale = quick, translate_x = quick, translate_y = quick } },
    tip.popup,
    stack_popup(g),
  }
end

-- Widgets at the dock's end: [dock] widgets, slots separated by spaces, a
-- slot of several joined by + (player+clock) paged with the wheel. player
-- (what's playing: its cover plays and pauses), clock.
local slots = {}
for word in conf.get("dock", "widgets", ""):gmatch("%S+") do
  local slot = {}
  for name in word:gmatch("[^+]+") do
    if name == "player" or name == "clock" then slot[#slot + 1] = name end
  end
  if #slot > 0 then slots[#slots + 1] = slot end
end
local page = {}
for i in ipairs(slots) do page[i] = state(1) end
if #slots > 0 then player.showing("dock", true) end

local widget = {}
function widget.player()
  if not media.present or not media.title then
    return Box { width = button, height = button, justify = "center", align = "center",
                 Icon { "music_off", size = icon_size * 0.6, color = style.on_variant } }
  end
  if side then
    return Box { width = button, height = button, radius = style.round(button * 0.32), clip = true, cursor = "pointer",
                 on_click = function() media.play_pause() end,
                 media.art and Image { media.art, width = button, height = button, fit = "cover" }
                   or Icon { "music_note", size = icon_size * 0.7, fill = 1, color = style.primary } }
  end
  return player.compact { id = "dock:player", height = button, width = 150, pill = true, cover_click = true }
end
function widget.clock()
  local t = clock.format("%H:%M")
  if side then
    return Column { width = button, height = button, justify = "center", align = "center", gap = 0,
      Text { t:sub(1, 2), font = style.font .. ":bold", size = 15, color = style.on_surface },
      Text { t:sub(4, 5), font = style.font .. ":bold", size = 15, color = style.primary } }
  end
  return Column { height = button, padding = { 0, 10 }, justify = "center", align = "center", gap = 0,
    Text { t, font = style.font .. ":bold", size = 17, color = style.on_surface },
    ui.text(clock.format("%a %-d %b"), { size = 11, color = style.on_variant }) }
end

local function widget_slot(i, slot)
  local n = page[i].value
  if n > #slot then n = 1 end
  local dots
  if #slot > 1 then
    dots = (side and Row or Column) { gap = 3, align = "center" }
    for k in ipairs(slot) do
      dots[#dots + 1] = Box { width = 4, height = k == n and 10 or 4, radius = 2,
                              background = k == n and style.primary or style.outline, animate = { height = quick } }
    end
  end
  return (side and Column or Row) {
    id = "widget:" .. i, gap = 4, align = "center", radius = style.round(button * 0.32),
    on_scroll = #slot > 1 and function(dy, dx)
      local by = (dy ~= 0 and dy or dx) > 0 and 1 or -1
      page[i].value = (n - 1 + by) % #slot + 1
    end or nil,
    Box { id = "widget:" .. i .. ":" .. slot[n], enter = { opacity = 0, scale = 0.9 }, exit = { opacity = 0 },
          animate = { opacity = soft, scale = quick }, widget[slot[n]]() },
    dots,
  }
end

-- The launcher's button: a cookie in the primary container that turns as
-- the pointer comes onto it.
local launcher_tip = ui.tip("Apps", { key = "dock:launcher", place = inward })
local launcher_button = Box {
  id = "launcher",
  on_hover = launcher_tip.on_hover,
  width = button, height = button, justify = "center", align = "center",
  cursor = "pointer",
  on_click = function(b)
    launcher_tip.hide()
    if b == "right" then menu_for.value, menu_open.value = nil, true
    else callia.send("launcher", "toggle") end
  end,
  Box {
    id = "launcher:shape",
    width = button - 6, height = button - 6, shape = "square", justify = "center", align = "center",
    background = style.primary_container,
    hovered = { shape = "cookie9", rotation = 20, background = style.hover(style.primary_container, style.on_primary_container) },
    pressed = { scale = 0.9 },
    animate = { shape = style.morph, rotation = style.slide, background = soft, scale = quick },
    Icon { "apps", size = math.floor(icon_size * 0.7), fill = 1, color = style.on_primary_container },
  },
  launcher_tip.popup,
}

local function divider(id)
  return Box {
    id = id or "divider",
    width = side and button * 0.6 or 1, height = side and 1 or button * 0.6,
    background = style.outline, enter = { opacity = 0 }, animate = { opacity = soft },
  }
end

-- The dock at rest, along the edge: its padding, the gap between items.
local pad_along = side and pad or pad + 2
local item_gap = 4

local function items()
  local list, first_running = groups()
  local out = { launcher_button }
  -- Where each button's middle sits at rest, from the dock's start.
  local at = pad_along + button
  local centers = {}
  for i, g in ipairs(list) do
    if i == first_running and i > 1 then at = at + item_gap + 1 end
    centers[i] = at + item_gap + button / 2
    at = at + item_gap + button
  end
  local length = at + pad_along
  -- And from the edge's start, as the lens measures.
  local b = callia.bounds("edge")
  local edge_length = b and (side and b.height or b.width) or 0
  local start = full and (align == "start" and 0 or align == "end" and edge_length - length or (edge_length - length) / 2)
    or align == "start" and margin or align == "end" and edge_length - margin - length or (edge_length - length) / 2
  for i, g in ipairs(list) do
    if i == first_running and i > 1 then out[#out + 1] = divider() end
    out[#out + 1] = (g.folder and folder_button or app_button)(g, b and start + centers[i] or nil)
  end
  if #slots > 0 then
    out[#out + 1] = divider("divider:widgets")
    for i, slot in ipairs(slots) do out[#out + 1] = widget_slot(i, slot) end
  end
  return out
end

-- The menu: an app's (New window, Pin or Unpin, its rule, Close), or the dock's own.
local function menu()
  local g = menu_for.value
  local list = { id = "dock-menu", open = menu_open, place = "pointer", width = 230, icons = true }
  if g and g.folder then
    list[#list + 1] = { "Open folder", icon = "folder_open", on_click = function() exec.run("xdg-open " .. quote(g.folder)) end }
    list[#list + 1] = { "Unpin from the dock", icon = "keep_off", on_click = function() unpin_undoable(g.key, g.name) end }
  elseif g then
    if g.desktop then
      list[#list + 1] = { #g.windows > 0 and "New window" or "Open", icon = "open_in_new", on_click = function() launch(g) end }
      if g.pinned then
        list[#list + 1] = { "Unpin from the dock", icon = "keep_off", on_click = function() unpin_undoable(g.desktop, g.name) end }
      else
        list[#list + 1] = { "Pin to the dock", icon = "keep", on_click = function() pin(g.desktop) end }
      end
    end
    local app_id = g.windows[1] and g.windows[1].app_id
    if app_id and app_id ~= "" then
      list[#list + 1] = { "Rule for this app…", icon = "rule", on_click = function()
        apps.run("env CALLIA_SETTINGS_RULE=" .. quote(app_id) .. " callia app settings")
      end }
    end
    if #g.windows > 0 then
      list[#list + 1] = "-"
      list[#list + 1] = { #g.windows > 1 and ("Close " .. #g.windows .. " windows") or "Close", icon = "close",
                          danger = true,
                          on_click = function() for _, w in ipairs(g.windows) do compositor.close(w.id) end end }
    end
  else
    list[#list + 1] = { "Dock settings", icon = "settings",
                        on_click = function() apps.run("env CALLIA_SETTINGS_PAGE=dock callia app settings") end }
  end
  return ui.menu(list)()
end

-- Away from the screen while hidden, past its shadow. Shown, it stands
-- off the edge by its gap (the gap is in the translation, not the layout,
-- so the dock's place never moves while it slides).
local away = thickness + margin + shadow_room + fillet + 4
local function offset()
  local d = shown() and -margin or away
  if edge == "bottom" then return 0, d end
  return edge == "left" and -d or d, 0
end

local frost = not full and style.glass_on("dock") and style.frost(thickness / 2) or nil
local fill = (style.glass_on("dock") and not full) and style.clear or style.surface

-- Coming, the slow spring: it settles into place. Going, a tween slow at
-- both ends, fading as it nears the edge: the spring, starting from rest,
-- was at its fastest just as the dock left the screen, and went in jumps.
local go_away = style.reduced_motion and style.fade or ease { duration = 0.34, curve = "in-out" }
local fade_away = ease { duration = 0.3, curve = "in" }

local function dock()
  local dx, dy = offset()
  local Line = side and Column or Row
  local t = {
    id = "dock",
    grow = full and 1 or nil,
    padding = side and { pad, pad } or { pad, pad_along }, gap = item_gap, align = "center",
    justify = full and align or nil,
    radius = full and 0 or style.round(thickness / 2),
    background = fill,
    shadow = not full and style.shadow or nil,
    translate_x = dx, translate_y = dy,
    opacity = shown() and 1 or 0,
    enter = edge == "bottom" and { translate_y = away, opacity = 0 }
      or { translate_x = edge == "left" and -away or away, opacity = 0 },
    -- Leaving (tiling mode): back off the edge the way it came.
    exit = edge == "bottom" and { translate_y = away, opacity = 0 }
      or { translate_x = edge == "left" and -away or away, opacity = 0 },
    -- The slide on and off the edge on the slow spring: on the default one
    -- its few dozen pixels go by in a blink.
    animate = { translate_x = shown() and style.motion.slow_spatial or go_away,
                translate_y = shown() and style.motion.slow_spatial or go_away,
                opacity = shown() and soft or fade_away,
                width = style.slide,
                height = style.slide },
    on_click = function(b) if b == "right" then menu_for.value, menu_open.value = nil, true end end,
    cursor = "default",
    frost or nil,
    items,
    menu,
  }
  if not full then return Line(t) end
  -- Full: the strip and its fillets slide together.
  local wrap = { id = "dock:full", grow = 1, self = "stretch" }
  for _, k in ipairs({ "translate_x", "translate_y", "opacity", "enter", "exit" }) do wrap[k], t[k] = t[k], nil end
  wrap.animate, t.animate = t.animate, nil -- Its length is the edge's, not its content's.
  t.grow, t.self = nil, "stretch"
  local fillets = Line {
    self = "stretch",
    style.fillet(edge, "start", fillet, fill), Spacer {}, style.fillet(edge, "end", fillet, fill),
  }
  local Across = side and Row or Column
  if edge == "left" then
    wrap[1], wrap[2] = Line(t), fillets
  else
    wrap[1], wrap[2] = fillets, Line(t)
  end
  return Across(wrap)
end

local along = align == "start" and "start" or align == "end" and "end" or "center"
local reach = thickness + margin -- The dock and the gap between it and the edge.
local held = reach + fillet      -- And the fillets, full width: windows keep clear of them too.
local trigger = 3                -- Hidden: the band at the edge that brings it back.

-- What holds the pointer: it never moves, so neither the dock sliding under
-- a still pointer nor the pointer crossing from the gap onto the icons counts
-- as leaving. Hidden, it's a thin band along the whole edge; shown, it's the
-- dock and the gap under it, and it's all the input the surface takes.
local hiding = showing ~= "always"
local function open() return not hiding or shown() end
local holder = (side and Column or Row) {
  id = "holder",
  grow = function() return (full or not open()) and 1 or 0 end,
  justify = along,
  align = edge == "left" and "start" or "end",
  width = side and function() return open() and held or trigger end or nil,
  height = not side and function() return open() and held or trigger end or nil,
  on_hover = hiding and function(inside_now)
    if inside_now then peek.value = true end
    on_hover(inside_now)
  end or nil,
  dock,
}

return Layer {
  layer = "top",
  anchor = edge,
  namespace = "callia-dock",
  visible = floating,
  input = "shape",
  cover = showing == "covered",
  exclusive = showing == "always" and held or 0,

  -- One size whether shown or not, so sliding away is never cut off; with
  -- room above for the lens. It never moves, so the lens measures on it.
  (side and Column or Row) {
    id = "edge",
    self = "stretch",
    width = side and (held + shadow_room + rise) or nil,
    height = not side and (held + shadow_room + rise) or nil,
    on_motion = magnify > 1 and function(x, y)
      if shown() then lens.value = side and y or x end
    end or nil,
    on_hover = magnify > 1 and function(inside_now) if not inside_now then lens.value = nil end end or nil,
    padding = side and { margin, 0 } or { 0, margin },
    justify = full and "start" or along,
    align = edge == "left" and "start" or "end",
    holder,
  },
}
