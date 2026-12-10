-- The notification history: drops from the bar's bell (or `callia msg
-- history toggle`, or `notify history`). Newest first, an app's together;
-- what came while it was closed is marked unread until it opens.
--
-- A click on an entry runs its default action and removes it; the cross,
-- or a middle or right click, removes it; its buttons run their actions
-- while its sender still listens. The header turns do not disturb on and
-- off (cards stop, everything lands here; critical ones still show) and
-- clears the lot. A click outside or Escape closes it; once clicked it
-- takes keys: Escape closes, D toggles do not disturb, Delete clears.

local place = require("barlayout").panel()
local ui = require "ui"
local timefmt = require "timefmt"
local font = style.font
local width = 400       -- The card.
local pad = 16
local inner = width - 2 * pad
local icon_size = 36
local entry_pad = 12
local text_width = inner - 2 * entry_pad - icon_size - 12

local tone = style.tone
local surface = style.panel -- Glass with the compositor's blur, when panels have it.
local container = style.container
local container_high = style.container_high
local on_surface = style.on_surface
local on_variant = style.on_variant
local primary = style.primary
local on_primary = style.on_primary
local layer_hover = callia.alpha(style.on_surface, 0.07)

local quick = style.quick
local soft = style.soft

local icons = {
  bell = "notifications", bell_off = "notifications_off", bell_check = "notifications_active", close = "close",
  clear = "clear_all", info = "info", warning = "warning", error = "error",
  mail = "mail", download = "download", battery = "battery_full", wifi = "wifi",
  bluetooth = "bluetooth", music = "music_note", camera = "photo_camera", calendar = "calendar_today", task = "task_alt",
  update = "update", chat = "chat", check = "check",
}

local glyphs = {
  { "dialog%-information", icons.info }, { "dialog%-warning", icons.warning }, { "dialog%-error", icons.error },
  { "^mail", icons.mail }, { "download", icons.download }, { "^battery", icons.battery },
  { "^network", icons.wifi }, { "wifi", icons.wifi }, { "bluetooth", icons.bluetooth },
  { "^audio", icons.music }, { "^media", icons.music }, { "camera", icons.camera },
  { "calendar", icons.calendar }, { "appointment", icons.calendar }, { "^task", icons.task }, { "update", icons.update },
  { "^im%-", icons.chat }, { "emblem%-ok", icons.check },
}

local function glyph_for(name)
  for _, g in ipairs(glyphs) do
    if name:find(g[1]) then return g[2] end
  end
  return nil
end

local open = state(false)
callia.on_change(function() return open.value end, function(on) if on then ui.only("history") end end) -- One open at a time.
local origin = state(nil) -- Where it opened from (ui.origin), to grow out of it and back.
place.follow(function() return origin.value end, function() return width end, "card") -- Under what opened it.

local function set_open(on)
  open.value = on
  notifications.set_viewing(on)
end

-- Clearing waits for its Undo: the cards go at once, and are dismissed
-- when the snackbar's 6 s are up (only those: one that comes meanwhile
-- stays). Undo brings them back.
-- While a clear can be undone: "token id id ...", kept so it outlasts the
-- file running again (a new palette does that), its clock starting over.
local held_kept = callia.keep("held", "")
local hold_timer
local function held()
  local token, rest = held_kept.value:match("^(%S+)%s*(.*)$")
  if not token then return nil end
  local ids = {}
  for id in rest:gmatch("%S+") do ids[tonumber(id) or id] = true end
  return { token = token, ids = ids }
end
local function history()
  local all = notifications.history()
  local h = held()
  if not h then return all end
  local left = {}
  for _, n in ipairs(all) do if not h.ids[n.id] then left[#left + 1] = n end end
  return left
end
local function commit()
  if hold_timer then hold_timer:stop() hold_timer = nil end
  local h = held()
  held_kept.value = ""
  if h then for id in pairs(h.ids) do notifications.dismiss(id) end end
end
if held_kept.value ~= "" then hold_timer = callia.after(6, commit) end
local function clear()
  commit() -- An earlier clear still waiting goes through now.
  local ids, n = {}, 0
  for _, item in ipairs(notifications.history()) do ids[#ids + 1] = tostring(item.id) n = n + 1 end
  if n == 0 then return end
  local token = tostring(os.time()) .. ":" .. n
  held_kept.value = token .. " " .. table.concat(ids, " ")
  hold_timer = callia.after(6, commit)
  callia.send("snackbar", "show", "history", token,
              n == 1 and "1 notification cleared" or (n .. " notifications cleared"), "clear_all", "Undo")
end

-- `callia msg history dnd on` (or off): do not disturb, as Settings sets it.
callia.on_message(function(what, ...)
  local value = ...
  if what == "undo" then
    local h = held()
    if h and h.token == value then
      if hold_timer then hold_timer:stop() hold_timer = nil end
      held_kept.value = ""
    end
    return
  end
  if (what == "toggle" and not open.value) or what == "show" then origin.value = ui.origin(...) end
  if what == "toggle" then set_open(not open.value)
  elseif what == "show" then set_open(true)
  elseif what == "hide" then set_open(false)
  elseif what == "dnd" then notifications.set_dnd(value == "on") end
end)

local function label(text, size, color, weight)
  return Text { text, font = font .. (weight and (":" .. weight) or ""), size = size, color = color }
end

local function when(t)
  clock.format("%H:%M")
  local ago = os.time() - t
  if ago < 60 then return "now" end
  if ago < 3600 then return (ago // 60) .. " min" end
  if os.date("%j", t) == os.date("%j") then return timefmt.at(t) end
  return timefmt.at(t, "%a ")
end

-- A screenshot's image is shown whole under the text, not as the picture.
local function preview(n)
  return n.image and n.category and n.category:find("screenshot") and n.image or nil
end

local function picture(n, size)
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
  local tint = n.urgency == "critical" and style.danger or primary
  return Box {
    width = size, height = size, radius = style.round(size * 0.28), background = callia.alpha(tint, 0.16),
    glyph and Icon { glyph, size = size * 0.5, color = tint }
      or label(((n.app ~= "" and n.app or n.summary):sub(1, 1)):upper(), size * 0.42, tint, "bold"),
  }
end

local function icon_button(id, icon, click, on)
  return Box {
    id = id, width = 36, height = 36, radius = style.round(18),
    background = on and primary or container,
    hovered = { background = on and callia.mix(primary, on_surface, 0.12) or container_high },
    pressed = style.squeeze(18, 0.92),
    animate = { radius = style.quick, background = soft, scale = quick },
    on_click = click,
    Icon { icon, size = 18, color = on and on_primary or on_surface },
  }
end

local function entry(n)
  local actions = {}
  if n.open then
    for _, a in ipairs(n.actions) do
      local kind = style.button(a.key == "delete" and "danger" or "tonal") -- Red: it destroys something.
      actions[#actions + 1] = Box {
        id = "a" .. n.id .. a.key, grow = 1, height = 32, radius = style.round(16), padding = { 0, 12 },
        background = kind.background,
        hovered = { background = kind.hovered }, pressed = style.squeeze(16, 0.97),
        animate = { radius = style.quick, background = soft, scale = quick },
        on_click = function() notifications.invoke(n.id, a.key) end,
        label(a.label, 13, kind.text, "semibold"),
      }
    end
  end
  local runs = n.open and n.default
  local reveal = ui.reveal("h" .. n.id)
  local swipe = ui.swipe("h" .. n.id, inner, function() notifications.dismiss(n.id) end)
  return Column {
    id = "h" .. n.id, on_hover = reveal.on_hover,
    on_drag = swipe.on_drag, translate_x = swipe.translate_x, opacity = swipe.opacity,
    padding = entry_pad, gap = 10, radius = style.round(20),
    background = container,
    hovered = { background = callia.mix(container, on_surface, 0.04) },
    cursor = runs and "pointer" or "default",
    on_click = function(button)
      if not swipe.clicked() then return end
      if button == "left" and runs then notifications.invoke(n.id)
      elseif button ~= "left" then notifications.dismiss(n.id) end
    end,
    enter = { opacity = 0, translate_y = -8 },
    exit = { opacity = 0, translate_x = 60 },
    animate = { opacity = soft, translate_y = quick, translate_x = quick, background = soft },
    Row {
      gap = 12, align = "start",
      picture(n, icon_size),
      Column {
        gap = 2, grow = 1,
        Row {
          gap = 6, height = 20,
          n.unread and Box { width = 7, height = 7, radius = style.round(3.5), background = primary } or false,
          label(n.app ~= "" and n.app or "Notification", 12,
                n.urgency == "critical" and style.danger or on_variant, "semibold"),
          label("\u{00b7}", 12, on_variant),
          label(when(n.time), 12, on_variant),
          Spacer {},
          -- The close only while the pointer is on the card.
          reveal.wrap(Box {
            id = "x" .. n.id, width = 24, height = 24, radius = style.round(12),
            hovered = { background = layer_hover }, pressed = style.squeeze(12, 0.9),
            animate = { radius = style.quick, background = soft, scale = quick },
            on_click = function() notifications.dismiss(n.id) end,
            Icon { icons.close, size = 14, color = on_variant },
          }),
        },
        n.summary ~= "" and Text {
          n.summary, font = font .. ":bold", size = 14, color = on_surface,
          wrap = true, max_lines = 2, width = text_width,
        } or false,
        n.body ~= "" and Text {
          n.body, font = font, size = 13, color = on_variant, markup = true,
          wrap = true, max_lines = 3, width = text_width,
          on_link = notifications.open_link,
        } or false,
      },
    },
    preview(n) and Box {
      width = inner - 2 * entry_pad, height = math.floor((inner - 2 * entry_pad) * 9 / 16), radius = style.round(12),
      clip = true, background = container_high,
      Image { preview(n), width = inner - 2 * entry_pad, height = math.floor((inner - 2 * entry_pad) * 9 / 16),
              fit = "cover" },
    } or false,
    #actions > 0 and Row { gap = 8, actions } or false,
  }
end

-- Grouped by app: an app with more than one notification gets a header (its
-- name, a count, a chevron), its newest shown with the rest peeking under it
-- until it's expanded. The groups go by their newest notification.

local expanded = state({}) -- The apps whose groups are open.

local function app_of(n) return n.app ~= "" and n.app or "Notification" end

local function toggle_group(app)
  local now = {}
  for k, v in pairs(expanded.value) do now[k] = v end
  now[app] = not now[app] or nil
  expanded.value = now
end

local function group(app, items)
  local key = app:gsub("[^%w]", "_")
  local open_group = expanded.value[app]
  local unread = false
  for _, n in ipairs(items) do unread = unread or n.unread end
  local head = Row {
    id = "gh" .. key, height = 32, gap = 8, align = "center", padding = { 0, 4, 0, 8 }, radius = style.round(16),
    cursor = "pointer", hovered = { background = layer_hover }, pressed = style.squeeze(16, 0.98),
    animate = { background = soft, scale = quick, radius = quick },
    on_click = function() toggle_group(app) end,
    unread and Box { width = 7, height = 7, radius = style.round(3.5), background = primary } or false,
    label(app, 13, on_surface, "semibold"),
    -- The count, in a badge.
    Box { height = 20, min_width = 20, padding = { 0, 7 }, radius = style.round(10), justify = "center",
          align = "center", background = style.secondary_container,
          label(tostring(#items), 11, style.on_secondary_container, "bold") },
    Spacer {},
    Box {
      id = "gx" .. key, width = 28, height = 28, radius = style.round(14), justify = "center", align = "center",
      hovered = { background = layer_hover }, pressed = style.squeeze(14, 0.9),
      animate = { radius = quick, background = soft, scale = quick },
      on_click = function() for _, n in ipairs(items) do notifications.dismiss(n.id) end end,
      Icon { icons.clear, size = 16, color = on_variant },
    },
    Box {
      width = 28, height = 28, radius = style.round(14), justify = "center", align = "center",
      background = open_group and style.secondary_container or style.clear, animate = { background = soft },
      Icon { "keyboard_arrow_down", id = "gc" .. key, size = 20,
             color = open_group and style.on_secondary_container or on_variant,
             rotation = open_group and 180 or 0, animate = { rotation = quick } },
    },
  }
  local shown
  if open_group then
    local list = {}
    for _, n in ipairs(items) do list[#list + 1] = entry(n) end
    shown = List { id = "gl" .. key, gap = 4, list }
  else
    -- The newest, and the edges of two more under it.
    local function edge(i, inset)
      return items[i] and Box {
        id = "ge" .. key .. i, height = 6, width = inner - 2 * inset, self = "center",
        radius = { 0, 0, style.round(10), style.round(10) },
        background = callia.mix(container, on_surface, 0.03 * i), cursor = "pointer",
        on_click = function() toggle_group(app) end,
        enter = { opacity = 0, translate_y = -6 }, exit = { opacity = 0 },
        animate = { opacity = soft, translate_y = quick },
      } or false
    end
    shown = Column { id = "gs" .. key, gap = 0, align = "stretch", entry(items[1]), edge(2, 12), edge(3, 26) }
  end
  return Column {
    id = "g" .. key, gap = 4, align = "stretch",
    enter = { opacity = 0, translate_y = -8 }, exit = { opacity = 0, translate_x = 60 },
    animate = { opacity = soft, translate_y = quick, translate_x = quick },
    head, shown,
  }
end

local function header()
  local count = #history()
  return Row {
    gap = 10, padding = { 2, 4, 0, 4 },
    Icon { notifications.dnd and icons.bell_off or icons.bell, size = 20, color = primary },
    Column {
      gap = 0, grow = 1,
      label("Notifications", 17, on_surface, "bold"),
      label(notifications.dnd and "Do not disturb"
            or count == 0 and "All caught up"
            or count == 1 and "1 notification" or (count .. " notifications"), 12, on_variant),
    },
    icon_button("dnd", icons.bell_off, function() notifications.toggle_dnd() end, notifications.dnd),
    count > 0 and icon_button("clear", icons.clear, clear) or false,
  }
end

local function body()
  local list = {}
  local groups, order = {}, {}
  for _, n in ipairs(history()) do
    local app = app_of(n)
    if not groups[app] then groups[app] = {} order[#order + 1] = app end
    table.insert(groups[app], n)
  end
  for _, app in ipairs(order) do
    local items = groups[app]
    list[#list + 1] = #items == 1 and entry(items[1]) or group(app, items)
  end
  if #list == 0 then
    return Column {
      id = "empty", padding = { 28, 0 }, gap = 8, align = "center",
      enter = { opacity = 0 },
      Icon { icons.bell_check, size = 34, color = on_variant },
      label("No notifications", 14, on_surface, "semibold"),
      label("New ones show up here", 12, on_variant),
    }
  end
  return Scroll { id = "list", max_height = 560, fade = style.edge_fade, List { gap = 8, list } }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = 0, -- Below the bar, which stays clickable; the bar closes it.
  output = "focused",
  keyboard = "on_demand",
  namespace = "callia-history",
  visible = function() return open.value end,
  on_key = function(key)
    if key == "Escape" then set_open(false) return true end
    if key == "d" then notifications.toggle_dnd() return true end
    if key == "Delete" then clear() return true end
    return false
  end,

  Column {
    self = "stretch",
    -- Beside the bar, on its edge (lib/barlayout.lua).
    align = place.align, justify = place.justify, padding = place.padding,
    on_click = function() set_open(false) end,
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
      },
    })),
  },
}
