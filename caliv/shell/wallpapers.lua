-- The wallpaper picker: Super+W (`caliv msg wallpapers toggle`). Every
-- wallpaper in wall.conf's [browser] directories is a thin strip leaning
-- away; the selected one opens into a card in the middle, and the strips
-- slide along as the selection moves. The screen behind takes the selected
-- one's colours, blurred and darkened. The dots above keep the wallpapers
-- of one colour; typing searches their names (BackSpace erases).
--
--   Left, Right, the wheel     move          Enter, a click on the card   apply
--   Up, Down                   colour        Home, End                    first, last
--   Escape                     clear the search, then close

local font = theme.sans -- caliv.conf's [font] sans
local card_w, card_h = 760, 428 -- The selected one.
local strip_w, strip_h = 54, 380
local gap = 10
local side = 6                  -- Strips shown on each side.
local lean = 34                 -- Degrees the strips turn away.

local function tone(level) return caliv.mix(theme.background, theme.foreground, level) end
local surface = caliv.alpha(tone(0.05), 0.9)
local container = tone(0.12)
local on_surface = theme.foreground
local on_variant = caliv.alpha(theme.foreground, 0.65)
local primary = theme.accent

local slide = spring { stiffness = 260, damping = 28 }
local soft = ease { duration = 0.18 }

local icons = { search = "\u{f0349}", close = "\u{f0156}", check = "\u{f012c}", image = "\u{f02e9}" }

-- The colour dots: a wallpaper belongs to the one nearest its hue.
local dots = {
  { "red", "#e5484d", 0 }, { "orange", "#f76b15", 28 }, { "yellow", "#f5c518", 52 },
  { "green", "#46a758", 120 }, { "teal", "#12a594", 170 }, { "blue", "#3e63dd", 220 },
  { "purple", "#8e4ec6", 275 }, { "pink", "#d6409f", 325 }, { "grey", "#8b8d98", nil },
}

local function dot_of(w)
  if w.neutral then return "grey" end
  if not w.hue then return nil end
  local best, distance = nil, 361
  for _, d in ipairs(dots) do
    if d[3] then
      local delta = math.abs(w.hue - d[3]) % 360
      delta = math.min(delta, 360 - delta)
      if delta < distance then best, distance = d[1], delta end
    end
  end
  return best
end

local open = state(false)
local query = state("")
local colour = state(nil) -- A dot's name, or nil for all.
local selected = state(1)
local want = nil          -- A path to select once the list is built.

local function close() open.value = false end

local function matches()
  local q = query.value:lower()
  local list = {}
  for _, w in ipairs(wallpaper.list()) do
    if (q == "" or w.name:lower():find(q, 1, true))
      and (not colour.value or dot_of(w) == colour.value) then
      list[#list + 1] = w
    end
  end
  return list
end

local function index_of(list, path)
  for i, w in ipairs(list) do
    if w.path == path then return i end
  end
  return nil
end

local function show()
  query.value, colour.value = "", nil
  local list = matches()
  selected.value = index_of(list, wallpaper.path) or 1
  open.value = true
end

caliv.on_message(function(what)
  if what == "toggle" then
    if open.value then close() else show() end
  elseif what == "show" then show()
  elseif what == "hide" then close()
  elseif what == "rescan" then wallpaper.rescan()
  end
end)

-- Keep the same wallpaper selected while the filter changes, when it's
-- still there.
local function refilter(apply)
  local before = matches()[selected.value]
  apply()
  local list = matches()
  selected.value = before and index_of(list, before.path) or 1
end

local function move(by)
  local count = #matches()
  if count == 0 then return end
  selected.value = math.max(1, math.min(count, selected.value + by))
end

local function apply(w)
  if not w then return end
  local ok = wallpaper.set(w.path)
  if ok then close() end
end

local function cycle_colour(by)
  local at = 0
  for i, d in ipairs(dots) do
    if d[1] == colour.value then at = i end
  end
  at = (at + by) % (#dots + 1)
  refilter(function() colour.value = at > 0 and dots[at][1] or nil end)
end

local function on_key(key, mods, text)
  if key == "BackSpace" then
    if query.value ~= "" then
      refilter(function() query.value = query.value:gsub("[%z\1-\127\194-\244][\128-\191]*$", "") end)
    end
  elseif text and text ~= "" and not mods.ctrl and not mods.alt and not mods.super
         and text:byte(1) >= 32 and text:byte(1) ~= 127 then
    refilter(function() query.value = query.value .. text end)
  elseif key == "Escape" then
    if query.value ~= "" then refilter(function() query.value = "" end) else close() end
  elseif key == "Left" then move(-1)
  elseif key == "Right" then move(1)
  elseif key == "Home" then move(-math.huge)
  elseif key == "End" then move(math.huge)
  elseif key == "Up" then cycle_colour(-1)
  elseif key == "Down" then cycle_colour(1)
  elseif key == "Return" then apply(matches()[selected.value])
  elseif mods.ctrl and key == "u" then refilter(function() query.value = "" end)
  else return false
  end
  return true
end

local function stem(name) return (name:gsub("%.[^.]+$", "")) end

-- One wallpaper: the card when selected, a leaning strip otherwise.
local function item(w, offset, index)
  local chosen = offset == 0
  local distance = math.abs(offset)
  local thumb = wallpaper.thumbnail(w.path)
  local current = w.path == wallpaper.path
  return Box {
    id = w.path,
    width = chosen and card_w or strip_w,
    height = chosen and card_h or strip_h - distance * 10,
    radius = chosen and 26 or 16,
    clip = true,
    background = container,
    tilt = chosen and 0 or (offset < 0 and lean or -lean),
    perspective = 900,
    opacity = chosen and 1 or math.max(0.25, 1 - distance * 0.12),
    border = chosen and 2 or 0,
    border_color = caliv.alpha(on_surface, 0.85),
    shadow = chosen and { y = 18, blur = 48, color = "#000000aa" } or { y = 6, blur = 16, color = "#00000066" },
    cursor = "pointer",
    on_click = function()
      if chosen then apply(w) else selected.value = index end
    end,
    hovered = not chosen and { opacity = 1 } or nil,
    enter = { opacity = 0, scale = 0.9 },
    exit = { opacity = 0, scale = 0.9 },
    animate = {
      width = slide, height = slide, tilt = slide, position = slide, radius = slide,
      opacity = soft, scale = slide, border = soft,
    },
    thumb and Image { thumb, self = "stretch", fit = "cover", enter = { opacity = 0 }, animate = { opacity = soft } }
      or Icon { icons.image, size = chosen and 40 or 18, color = on_variant },
    -- The one that's on now.
    chosen and current and Column {
      self = "stretch", padding = 14, align = "start", justify = "start",
      Row {
        height = 30, radius = 15, padding = { 0, 12 }, gap = 6,
        background = caliv.alpha("#000000", 0.55),
        enter = { opacity = 0 },
        Icon { icons.check, size = 15, color = "#ffffff" },
        Text { "Current", font = font .. ":semibold", size = 12, color = "#ffffff" },
      },
    } or nil,
  }
end

local function accordion()
  local list = matches()
  if #list == 0 then
    return Column {
      id = "none", height = card_h, gap = 8, align = "center",
      enter = { opacity = 0 },
      Text { wallpaper.list()[1] and "No wallpapers match" or "No wallpapers found",
             font = font .. ":semibold", size = 18, color = on_surface },
      Text { wallpaper.list()[1] and "Escape clears the search" or "wall.conf's [browser] directories has none",
             font = font, size = 13, color = on_variant },
    }
  end
  local at = math.max(1, math.min(#list, selected.value))
  local items = {}
  for offset = -side, side do
    local w = list[at + offset]
    -- Room where the list runs out, so the card stays in the middle.
    items[#items + 1] = w and item(w, offset, at + offset) or Box { width = strip_w, height = 1 }
  end
  return Row {
    id = "accordion", gap = gap, height = card_h + 20,
    on_scroll = function(down, right)
      local by = (down ~= 0 and down) or right or 0
      if by ~= 0 then move(by > 0 and 1 or -1) end
    end,
    items,
  }
end

local function dot(d)
  local on = colour.value == d[1]
  return Box {
    id = "dot-" .. d[1], width = 26, height = 26, radius = 13,
    border = on and 2 or 0, border_color = on_surface,
    hovered = { scale = 1.12 }, pressed = { scale = 0.92 },
    animate = { scale = slide, border = soft },
    cursor = "pointer",
    on_click = function() refilter(function() colour.value = (not on) and d[1] or nil end) end,
    Box { width = 18, height = 18, radius = 9, background = d[2] },
  }
end

local function controls()
  local row = {}
  for _, d in ipairs(dots) do row[#row + 1] = dot(d) end
  return Row {
    id = "controls", gap = 16, height = 48, padding = { 0, 8, 0, 18 }, radius = 24,
    background = surface,
    border = 1, border_color = caliv.alpha(on_surface, 0.08),
    on_click = function() end,
    Icon { icons.search, size = 18, color = on_variant },
    Input {
      id = "query", width = 220, size = 15, font = font,
      value = function() return query.value end,
      placeholder = "Type to search",
      -- Not focused: the picker takes the keys, so the arrows always move it.
    },
    Box { width = 1, height = 22, background = caliv.alpha(on_surface, 0.12) },
    Row { gap = 4, row },
  }
end

local function caption()
  local list = matches()
  local w = list[math.max(1, math.min(#list, selected.value))]
  if not w then return Box { height = 40 } end
  return Column {
    id = "caption", gap = 2, align = "center", height = 40,
    Text { stem(w.name), font = font .. ":semibold", size = 16, color = "#ffffff" },
    Text { selected.value .. " of " .. #list, font = font, size = 12, color = "#ffffffaa" },
  }
end

-- Behind it all: the selected wallpaper, blurred and darkened.
local function backdrop()
  local list = matches()
  local w = list[math.max(1, math.min(#list, selected.value))]
  local soft_image = w and wallpaper.thumbnail(w.path, true)
  return Box {
    id = "backdrop", self = "stretch", background = "#000000",
    enter = { opacity = 0 }, exit = { opacity = 0 },
    animate = { opacity = ease { duration = 0.25 } },
    soft_image and Image {
      soft_image, id = "soft:" .. w.path, self = "stretch", fit = "cover", opacity = 0.75,
      enter = { opacity = 0 }, exit = { opacity = 0 },
      animate = { opacity = ease { duration = 0.35 } },
    } or nil,
    Box { self = "stretch", background = "#00000066" },
  }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = -1,
  output = "focused",
  keyboard = "exclusive",
  namespace = "caliv-wallpapers",
  visible = function() return open.value end,
  on_key = on_key,

  backdrop,

  Column {
    self = "stretch", align = "center", justify = "center", gap = 26,
    on_click = close,
    cursor = "default",
    enter = { opacity = 0, scale = 0.97 }, exit = { opacity = 0, scale = 0.97 },
    animate = { opacity = ease { duration = 0.22, curve = "out" }, scale = spring { stiffness = 320, damping = 30 } },
    controls,
    accordion,
    caption,
  },
}
