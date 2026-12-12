-- The wallpaper picker, in one of five styles, picker.conf's [wallpapers]
-- style (the buttons at the end of its header switch it). It opens as it
-- starts, sets the choice (wallpaper.set) and ends when it
-- closes; callia-picker run again closes it.
--
--   accordion  every wallpaper in picker.conf's [browser] directories a thin
--              strip leaning away; the selected one opens into a card in
--              the middle, and the strips slide along as it moves
--   slant      slanted slices side by side, each a strip of a wallpaper; the
--              selected one opens wide between them, and one of another shape
--              than the card is shown whole, over itself blurred
--   wall       all of them as a wall of tiles in rows of one height, each
--              at its own shape, scrolling down; for folders too big to
--              go through a dozen at a time
--   sand       one large card over a strip of the ones either side; moving
--              on, its picture blows away in sand as the next one's grains
--              drift in
--   pop        the selected one framed, what's in front in it standing out
--              of the frame; what's in front and what's behind shift apart
--              as the pointer moves. Needs the settings' subject detection
--
-- The screen behind takes the selected one's colours, blurred and
-- darkened; or, with [wallpapers] background = wallpaper, nothing is drawn
-- there: the picker is over the desktop and its windows. The dots above keep
-- the wallpapers of one colour; typing searches their names (BackSpace erases).
--
--   Left, Right                move          Enter, a click on the chosen one   apply
--   Up, Down                   wall: the row above, below; the others: colour
--   Tab, Shift+Tab             colour        Home, End                          first, last
--   the wheel                  wall: scroll; the others: move
--   Page Up, Page Down         wall: a screenful of rows
--   Ctrl+I, a right-click on the chosen one, its (i)
--                              turn it over: its size, file, folder, date
--                              and colours on the back
--   the gear                   its settings, in a window
--   Ctrl+1, 2, 3, the first buttons
--                              the library, Wallhaven, Steam's Workshop
--                              (lib/online.lua): typing searches there, and
--                              choosing one downloads it into the library
--   Escape                     turn it back, clear the search, then close

local ui = require "ui"
local conf = require "conf"
local online = require "online"
local modal = ui.motion("modal") -- How it opens and closes.
local font = style.font
local card_w, card_h = 760, 428 -- The selected one.
local strip_w, strip_h = 54, 380
local gap = 10
local side = 6                  -- Strips shown on each side.
local lean = 34                 -- Degrees the strips turn away.

local tone = style.tone
local surface = style.surface
local container = style.container
local on_surface = style.on_surface
local on_variant = style.on_variant
local primary = style.primary

-- The chosen one's ring touches its picture: over the edge by half a pixel, so
-- nothing behind shows between them.
local snug = -0.5

local slide = style.slide
local soft = style.soft
-- The accordion's and the slant's cards trading places, and what lies on the
-- chosen one: it fades in once the card has mostly opened, and goes at once.
local glide = style.glide
local arrive = ease { duration = 0.25, curve = "out", delay = 0.18 }

local icons = { search = "search", close = "close", check = "check", image = "image", info = "info",
                folder = "folder", size = "aspect_ratio", file = "draft", date = "calendar_today",
                palette = "palette", back = "flip",
                settings = "settings", display = "monitor", displays = "devices", library = "photo_library", wallhaven = "public", steam = "smart_display",
                globe = "travel_explore", error = "error", accordion = "view_carousel", wall = "grid_view", sand = "grain",
                video = "play_arrow", slant = "view_array", pop = "photo_frame" }

-- Whether the desktop itself is seen behind, rather than the blurred wallpaper.
local function plain_background() return conf.get("wallpapers", "background", "blurred") == "wallpaper" end
-- How faded a card beside the chosen one is: over the desktop not at all, or
-- the windows there would show through it.
local function faded(opacity) return opacity > 0 and plain_background() and 1 or opacity end

-- The style: accordion, slant, wall, sand or pop.
local styles = { accordion = true, slant = true, wall = true, sand = true, pop = true }
local function picker_style()
  local name = conf.get("wallpapers", "style", "accordion")
  return styles[name] and name or "accordion"
end

-- The colour dots: a wallpaper belongs to the one nearest its hue. Each
-- dot is the primary of the Material scheme grown from its hue; grey is
-- the outline.
local function hue_seed(h)
  -- A saturated colour of hue h (HSV, full value and saturation).
  local function f(n)
    local k = (n + h / 60) % 6
    return 1 - math.max(0, math.min(k, 4 - k, 1))
  end
  return string.format("#%02x%02x%02x", math.floor(f(5) * 255 + 0.5), math.floor(f(3) * 255 + 0.5),
                       math.floor(f(1) * 255 + 0.5))
end
local dots = {
  { "red", nil, 0 }, { "orange", nil, 28 }, { "yellow", nil, 52 }, { "green", nil, 120 }, { "teal", nil, 170 },
  { "blue", nil, 220 }, { "purple", nil, 275 }, { "pink", nil, 325 }, { "grey", nil, nil },
}
local function dot_colour(d)
  if not d[3] then return style.outline end
  -- The light scheme's primary: deep enough that red and orange stay apart in either mode.
  return callia.scheme(hue_seed(d[3]), false, "vibrant").primary
end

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

-- Kept across runs: writing picker.conf (the header's style buttons do)
-- runs the component again, and the picker stays as it was.
local open = callia.keep("open", false)
local query = callia.keep("query", "")
local colour = callia.keep("colour", nil) -- A dot's name, or nil for all.
local selected = callia.keep("selected", 1)
local source = callia.keep("source", "library") -- Or "wallhaven" or "steam".
local function web() return source.value ~= "library" end
-- The chosen card turned over to its back (its path), or nil.
local flipped = callia.keep("flipped", nil)

-- The end of the app, once the exit has played.
local function close()
  if not open.value then return end
  open.value = false
  callia.after(0.6, callia.quit)
end

-- A wallpaper's picture: a search result's is its preview, until the picture
-- itself is here.
local function thumbnail(path, kind)
  if not online.is(path) then return wallpaper.thumbnail(path, kind) end
  local full, preview = online.files(path)
  return full and wallpaper.thumbnail(full, kind) or preview and wallpaper.thumbnail(preview, kind) or nil
end

-- A video moves while the pointer is on it, over its still: w's own, or the
-- moving preview Steam has of one (not of all). In the styles with a large
-- card the chosen one does too, while the pointer is on no other: one at a time.
local rested = state(nil) -- The path that's been chosen for a moment.
local hovering = state(nil) -- The one the pointer has been on for a moment.
local function is_video(w) return w.video or not online.is(w.path) and online.plays(w.path) end
local hover_soon
local function video_hover(w)
  if not is_video(w) then return nil end
  return function(inside)
    if inside then
      if hover_soon then hover_soon.timer:stop() end
      hover_soon = { path = w.path, timer = callia.after(0.25, function() hover_soon, hovering.value = nil, w.path end) }
    else
      -- The next one's coming may be heard before this one's going.
      if hover_soon and hover_soon.path == w.path then hover_soon.timer:stop() hover_soon = nil end
      if hovering.value == w.path then hovering.value = nil end
    end
  end
end
local function moving_picture(w, t)
  local hovered = hovering.value
  if (hovered or rested.value) ~= w.path or theme.reduced_motion then return nil end
  -- Asked last, and so of one tile only: it reads picker.conf.
  if not hovered and picker_style() == "wall" then return nil end
  local file = w.path
  if online.is(file) then
    file = select(2, online.files(file))
    if not file or not file:find("%.gif$") then return nil end
  elseif not online.plays(file) then
    return nil
  end
  t = t or {}
  t[1], t.id, t.self, t.fit = file, "moving:" .. file, "stretch", "cover"
  t.enter, t.exit, t.animate = { opacity = 0 }, { opacity = 0 }, { opacity = soft }
  return Image(t)
end

-- The display it chooses for: one's name, or nil for all of them. Only with
-- [wallpaper] displays = separate, and then first the one it was opened for
-- (its argument, from Settings) or the one it's on.
local target = callia.keep("target", false) -- false: not chosen; "": all.
local function choosing() return wallpaper.separate and #callia.displays() > 1 end
local function target_display()
  if not choosing() then return nil end
  local wanted = target.value or callia.args[1]
  if wanted == "" then return nil end
  local here
  for _, display in ipairs(callia.displays()) do
    if display.name == wanted then return wanted end
    if display.here then here = display.name end
  end
  return here
end
local function shown_path() return wallpaper.on(target_display()).path end
online.shown = shown_path

local function is_current(w)
  if online.is(w.path) then return online.current(w) end
  return w.path == shown_path()
end

-- What a search in the library looks through: the name, and the folders it's
-- in under the library's own.
local roots = {}
for part in conf.get("browser", "directories", "~/Pictures/Wallpapers"):gmatch("[^,]+") do
  roots[#roots + 1] = part:gsub("^%s+", ""):gsub("%s+$", ""):gsub("^~", function() return os.getenv("HOME") or "" end)
                          :gsub("/+$", "") .. "/"
end
local searched = {} -- By path, as there may be thousands.
local function searched_in(w)
  local text = searched[w.path]
  if not text then
    text = w.name
    for _, root in ipairs(roots) do
      if w.path:sub(1, #root) == root then text = text .. "/" .. w.path:sub(#root + 1) break end
    end
    text = text:lower()
    searched[w.path] = text
  end
  return text
end
-- Every word is in it, in any order.
local function has_words(w, words)
  if #words == 0 then return true end
  local text = searched_in(w)
  for _, word in ipairs(words) do
    if not text:find(word, 1, true) then return false end
  end
  return true
end

local found = {} -- The last search's, as it's asked for many times a build.
local function matches()
  if web() then
    local list = online.list()
    for _, w in ipairs(list) do if not w.width then online.size(w) end end
    return list
  end
  local all = wallpaper.list() -- The same table while nothing in it changed.
  if found.all == all and found.query == query.value and found.colour == colour.value then return found.list end
  local words = {}
  for word in query.value:lower():gmatch("%S+") do words[#words + 1] = word end
  local list = {}
  for _, w in ipairs(all) do
    if has_words(w, words)
      and (not colour.value or dot_of(w) == colour.value) then
      list[#list + 1] = w
    end
  end
  found = { all = all, query = query.value, colour = colour.value, list = list }
  return list
end

local function index_of(list, path)
  for i, w in ipairs(list) do
    if w.path == path then return i end
  end
  return nil
end

-- The wall's, defined below.
local wall_size, wall_layout
local opened_row = 1 -- The chosen one's row when the picker opened: the rows stagger in from it.

local function show()
  query.value, colour.value, flipped.value, source.value = "", nil, nil, "library"
  local list = matches()
  selected.value = index_of(list, shown_path()) or 1
  if picker_style() == "wall" then
    opened_row = wall_layout(list, (wall_size())).where[selected.value] or 1
  end
  open.value = true
end

-- Not again when picker.conf changes and this file runs again.
local started = callia.keep("started", false)
if not started.value then
  callia.after(0.02, function() started.value = true show() end)
end

-- Keep the same wallpaper selected while the filter changes, when it's
-- still there.
local typing -- Until a search on the web starts: typing is over.
local function look(after)
  if typing then typing:stop() end
  typing = callia.after(after or 0.02, function()
    typing = nil
    if not web() then return end
    selected.value = 1
    online.search(source.value, query.value:gsub("^%s+", ""):gsub("%s+$", ""), source.value == "wallhaven" and colour.value or nil)
  end)
end

local function refilter(apply)
  if web() then
    apply()
    return look(0.5)
  end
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

-- Other folders in picker.conf: the list is another one, maybe shorter, as
-- this file runs again or when it's scanned again.
local function keep_in_range()
  if web() then return end
  selected.value = math.max(1, math.min(#matches(), selected.value))
end
if started.value then keep_in_range() end
callia.on_change(function() return #wallpaper.list() end, keep_in_range)

-- Another display: what's on it is the chosen one.
callia.on_change(function() return target_display() or "" end, function()
  if open.value and not web() then selected.value = index_of(matches(), shown_path()) or selected.value end
end)
local function next_display()
  if not choosing() then return end
  local displays, now = callia.displays(), target_display()
  local at = 0
  for i, display in ipairs(displays) do if display.name == now then at = i end end
  local following = displays[at + 1]
  target.value = following and following.name or ""
end

local resting_on
local function chosen_path()
  local w = open.value and matches()[selected.value]
  return w and w.path
end
local function rest(path)
  if resting_on then resting_on:stop() end
  rested.value = nil
  resting_on = callia.after(0.6, function() resting_on, rested.value = nil, path end)
end
callia.on_change(chosen_path, rest)
rest(chosen_path()) -- Run again while open (its settings changed), nothing changes.

-- Moving on turns the card back: the next one shows its picture.
callia.on_change(function() return selected.value end, function() flipped.value = nil end)

local function go_to(name)
  if source.value == name then return end
  source.value, flipped.value = name, nil
  selected.value = 1
  online.stop()
  if name == "library" then
    selected.value = index_of(matches(), shown_path()) or 1
  else
    look()
  end
end

-- The web's: the next page before the end is reached, and the chosen one's
-- picture itself once it's been there a moment.
local resting
local function settle()
  if resting then resting:stop() resting = nil end
  if not web() then return end
  local list = online.list()
  if #list == 0 then return end
  if selected.value > #list - 10 then online.more() end
  if selected.value > #list and not online.has_more() then selected.value = #list end
  resting = callia.after(0.4, function()
    resting = nil
    local w = online.list()[selected.value]
    if web() and w then online.want(w.path) end
  end)
end
callia.on_change(function() return selected.value .. " " .. #online.list() .. " " .. online.status() end, settle)
callia.on_change(function() return selected.value end, function() online.clear_note() end)
-- This file ran again: the search is too, from the answers kept.
if started.value and web() then
  online.search(source.value, query.value, source.value == "wallhaven" and colour.value or nil)
end

local function flip(w)
  if not w then return end
  flipped.value = flipped.value ~= w.path and w.path or nil
end

local function apply(w)
  if not w then return end
  if not open.value then return end
  if online.is(w.path) then
    if online.busy() then return end
    -- One that's downloaded is set with the picker left open, to carry on
    -- looking; one that was here already closes it, as in the library.
    local here = online.way(w) == "have"
    local display = target_display()
    online.fetch(w.path, function(file)
      if not open.value or not file then return end
      local ok, why = wallpaper.set(file, display)
      if not ok then callia.log("can't set " .. file .. ": " .. tostring(why)) elseif here then close() end
    end)
    return
  end
  local ok, why = wallpaper.set(w.path, target_display())
  if ok then close() else callia.log("can't set " .. w.path .. ": " .. why) end
end

local function cycle_colour(by)
  if source.value == "steam" then return end -- It can't look for one.
  local at = 0
  for i, d in ipairs(dots) do
    if d[1] == colour.value then at = i end
  end
  at = (at + by) % (#dots + 1)
  refilter(function() colour.value = at > 0 and dots[at][1] or nil end)
end

-- The wall: rows of one height (a Scroll of items needs that), each as
-- many wallpapers as fit at their own shapes, then widened or narrowed a
-- little to fill the row exactly (the picture covers its tile, so that's a
-- small crop, not a stretch). The last row keeps its widths.
local wall_gap = 10
local wall_height = 200 -- Each row.

-- From the screen when building; from the last build's when a key or a
-- message asks (screen is only there while building).
local seen_w, seen_h = 1920, 1080
function wall_size()
  if screen and screen.width then seen_w, seen_h = screen.width, screen.height end
  return math.floor(math.min(seen_w - 120, 1720)), math.floor(math.min(seen_h - 290, 880))
end

local function wall_page() return math.max(1, math.floor(select(2, wall_size()) / (wall_height + wall_gap))) end

-- Width over height: its own once the worker has seen it, 16:9 until then.
local function shape(w)
  local a = w.width and w.height and w.height > 0 and w.width / w.height or 16 / 9
  return math.max(0.5, math.min(3.2, a))
end

-- { rows = { { first, last, items, widths }, ... }, where = { [index] = row } },
-- kept while the list and the width are the same, so each row's table is too
-- (the Scroll builds a row again only when its table changes).
local memo = {}
function wall_layout(list, width)
  -- The library's list is another table when anything in it is (matches);
  -- a search's learns its shapes as the previews come.
  local known = 0
  if web() then for _, w in ipairs(list) do if w.width then known = known + 1 end end end
  if memo.list == list and memo.width == width and memo.known == known then return memo end
  local rows, where = {}, {}
  local i, n = 1, #list
  while i <= n do
    local sum, j = shape(list[i]), i + 1
    while j <= n do
      local a = shape(list[j])
      local with = (sum + a) * wall_height + (j - i) * wall_gap
      if with > width then
        -- Take it when that's nearer the row's height than leaving it out.
        local without = sum * wall_height + (j - i - 1) * wall_gap
        if with - width < width - without then sum, j = sum + a, j + 1 end
        break
      end
      sum, j = sum + a, j + 1
    end
    local last = j - 1
    local gaps = (last - i) * wall_gap
    local scale = (width - gaps) / (sum * wall_height)
    if last == n then scale = math.min(scale, 1) end
    local row = { first = i, last = last, items = {}, widths = {} }
    local used = 0
    for k = i, last do
      local wd = math.floor(shape(list[k]) * wall_height * scale)
      row.items[#row.items + 1], row.widths[#row.widths + 1] = list[k], wd
      used = used + wd
      where[k] = #rows + 1
    end
    if scale ~= 1 or last ~= n then row.widths[#row.widths] = row.widths[#row.widths] + (width - gaps - used) end
    rows[#rows + 1] = row
    i = last + 1
  end
  memo = { list = list, width = width, known = known, rows = rows, where = where }
  return memo
end

-- Up or down by rows: to the one nearest straight above or below.
local function move_rows(by)
  local list = matches()
  if #list == 0 then return end
  local layout = wall_layout(list, (wall_size()))
  local at = math.max(1, math.min(#list, selected.value))
  local r = layout.where[at]
  local row = layout.rows[r]
  local x = 0
  for k = 1, at - row.first do x = x + row.widths[k] + wall_gap end
  x = x + row.widths[at - row.first + 1] / 2
  local to = math.max(1, math.min(#layout.rows, r + by))
  if to == r then -- Past the first or last row: its first or last.
    selected.value = by < 0 and 1 or #list
    return
  end
  local target, left = layout.rows[to], 0
  selected.value = target.last
  for k, wd in ipairs(target.widths) do
    if x < left + wd + wall_gap then
      selected.value = target.first + k - 1
      break
    end
    left = left + wd + wall_gap
  end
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
    if flipped.value then flipped.value = nil
    elseif query.value ~= "" then refilter(function() query.value = "" end) else close() end
  elseif key == "Left" then move(-1)
  elseif key == "Right" then move(1)
  elseif key == "Home" then move(-math.huge)
  elseif key == "End" then move(math.huge)
  elseif key == "Tab" then cycle_colour(1)
  elseif key == "ISO_Left_Tab" then cycle_colour(-1)
  elseif key == "Up" then
    local now = picker_style()
    if now == "wall" then move_rows(-1) else cycle_colour(-1) end
  elseif key == "Down" then
    local now = picker_style()
    if now == "wall" then move_rows(1) else cycle_colour(1) end
  elseif key == "Page_Up" and picker_style() == "wall" then move_rows(-wall_page())
  elseif key == "Page_Down" and picker_style() == "wall" then move_rows(wall_page())
  elseif key == "Return" then
    if web() and typing then look() else apply(matches()[selected.value]) end
  elseif mods.ctrl and key == "1" then go_to("library")
  elseif mods.ctrl and key == "2" then go_to("wallhaven")
  elseif mods.ctrl and key == "3" then go_to("steam")
  elseif mods.ctrl and key == "d" then next_display()
  elseif mods.ctrl and key == "i" then flip(matches()[selected.value])
  elseif mods.ctrl and key == "u" then refilter(function() query.value = "" end)
  else return false
  end
  return true
end

local function stem(name) return (name:gsub("%.[^.]+$", "")) end
local function title_of(w) return w.source == "steam" and w.name or stem(w.name) end

-- The card flip: a card is two faces in one place, its picture and its
-- back. Turning over, the face showing turns edge on (tilt 90) and the
-- other turns in from the other edge, half the time each.
local function face(on, front, t)
  local shown = front ~= on -- The front shows when not flipped.
  t.self = "stretch"
  t.perspective = 1600
  -- Showing: 0. Hidden: edge on, the front one way and the back the other, so the turn carries on.
  t.tilt = (shown or theme.reduced_motion) and 0 or (front and 90 or -90)
  t.opacity = shown and 1 or 0
  t.animate = t.animate or {}
  -- The face going turns first, the one coming after it.
  t.animate.tilt = style.turn(not shown)
  t.animate.opacity = style.turn_swap
  return Box(t)
end

local info_memo = {}
local function info_of(w)
  local i = info_memo[w.path]
  if not i then
    i = online.is(w.path) and { bytes = w.bytes, width = w.video_width or w.width, height = w.video_height or w.height }
      or wallpaper.info and wallpaper.info(w.path) or {}
    info_memo[w.path] = i
  end
  return i
end

local function bytes_text(n)
  if not n then return nil end
  if n >= 1e9 then return string.format("%.1f GB", n / 1e9) end
  if n >= 1e6 then return string.format("%.1f MB", n / 1e6) end
  if n >= 1e3 then return string.format("%d KB", math.floor(n / 1e3 + 0.5)) end
  return n .. " bytes"
end

-- 3840 × 2160, with its everyday name and shape.
local function size_text(i)
  if not i.width then return nil end
  local w, h = i.width, i.height
  local short = math.min(w, h)
  local name = w <= h and "" or short >= 4320 and "8K" or short >= 2880 and "5K" or short >= 2160 and "4K"
    or short >= 1440 and "1440p" or short >= 1080 and "1080p" or short >= 720 and "720p" or nil
  local ratio
  for _, r in ipairs { { 16, 9 }, { 16, 10 }, { 21, 9 }, { 32, 9 }, { 4, 3 }, { 3, 2 }, { 1, 1 }, { 9, 16 } } do
    if math.abs(w / h - r[1] / r[2]) < 0.02 then ratio = r[1] .. ":" .. r[2] break end
  end
  if not ratio and w / h > 2.2 then ratio = "ultrawide" end
  local extra = {}
  if name and name ~= "" then extra[#extra + 1] = name end
  if ratio then extra[#extra + 1] = ratio end
  return w .. " × " .. h .. (#extra > 0 and ("  ·  " .. table.concat(extra, ", ")) or "")
end

local function folder_text(path)
  local dir = path:match("^(.*)/[^/]*$") or path
  local home = os.getenv("HOME")
  if home and dir:sub(1, #home) == home then dir = "~" .. dir:sub(#home + 1) end
  return dir
end

-- Its colours: the scheme the desktop grows from its hue, five swatches.
local function swatches(w, size)
  local seed = w.hue and not w.neutral and hue_seed(w.hue) or style.primary
  local scheme = callia.scheme(seed, true, w.neutral and "monochrome" or "tonal_spot")
  local row = { gap = 6 }
  for _, role in ipairs { "primary", "secondary", "tertiary", "primary_container", "surface_container_high" } do
    row[#row + 1] = Box { width = size, height = size, shape = "circle", background = scheme[role] }
  end
  return Row(row)
end

-- The back: the picture blurred and dark behind its details (bare: without
-- those two, for a card that draws them itself).
local function back(w, width, height, bare)
  local i = info_of(w)
  local small = height < 300
  local soft_image = thumbnail(w.path, true)
  local white, dim = on_surface, on_variant
  local function line(icon, text)
    if not text then return nil end
    return Row { gap = 10, align = "center",
                 Icon { icon, size = small and 14 or 17, color = dim },
                 Text { text, font = font, size = small and 11 or 14, color = white, max_width = width - (small and 60 or 110),
                        max_lines = 1 } }
  end
  local far = online.is(w.path)
  local kind = w.video and "Video" or (w.name:match("%.([^.]+)$") or ""):upper()
  local file = bytes_text(i.bytes)
  if file and kind ~= "" then file = kind .. "  ·  " .. file end
  return {
    soft_image and not bare and Image { soft_image, self = "stretch", fit = "cover" } or nil,
    not bare and Box { self = "stretch", background = callia.alpha(container, 0.72) } or nil,
    Column {
      self = "stretch", padding = small and 14 or 30, gap = small and 6 or 12, justify = "center",
      Text { title_of(w), font = font .. ":semibold", size = small and 14 or 24, color = white,
             max_width = width - (small and 28 or 60), max_lines = small and 1 or 2, wrap = true },
      Box { height = small and 0 or 4 },
      line(icons.size, size_text(i)),
      line(icons.file, file),
      not small and line(far and icons.globe or icons.folder, far and online.sources[w.source].label or folder_text(w.path)) or nil,
      not small and i.modified and line(icons.date, (os.date("%d %B %Y", i.modified):gsub("^0", ""))) or nil,
      not far and Box { height = small and 2 or 6 } or nil,
      not far and swatches(w, small and 14 or 22) or nil,
    },
    not small and Row {
      self = "stretch", padding = 18, align = "end", justify = "end",
      Text { (far and "Enter gets it" or "Enter sets it") .. "  ·  Ctrl+I turns back", font = font, size = 12, color = dim },
    } or nil,
  }
end

-- The round button in a front's corner that turns it over (calm: as the badge's).
local function flip_button(w, small, calm)
  local size = small and 28 or 34
  return Column {
    self = "stretch", padding = small and 8 or 14, align = "end", justify = "start",
    Box {
      id = "flip:" .. w.path, width = size, height = size, shape = "circle", justify = "center", align = "center",
      background = callia.alpha(style.inverse, 0.75), cursor = "pointer",
      hovered = { scale = 1.02, background = style.inverse }, pressed = { scale = 0.95 },
      animate = { scale = style.quick, background = soft, opacity = calm and arrive or nil },
      enter = { opacity = 0, scale = not calm and 0.6 or nil }, exit = { opacity = 0, scale = not calm and 0.6 or nil },
      on_click = function() flip(w) end,
      ui.tooltip { "Details (Ctrl+I)", Icon { icons.info, size = small and 16 or 19, color = style.on_inverse } },
    },
  }
end

-- The accordion's and the slant's cards are placed from the middle, each
-- where the ones before it end, and move there on the spring their widths
-- change on: their edges stay together all the way, also when the choice
-- changes again halfway. Some past the last one seen are there too, unseen,
-- so one that comes into view slides in with the rest.
local spare = 3
local moving -- Set while they move: one on its way out of view can still be clicked.
callia.on_change(function() return selected.value end, function()
  if moving then moving:stop() end
  moving = callia.after(0.5, function() moving = nil end)
end)
local now_at, last_at -- The chosen one's index, and the one before it.
local function choose(at)
  if at ~= now_at then last_at, now_at = now_at, at end
end
-- The middle of the card at offset, from the chosen one's: wide the chosen
-- one's width, narrow the others', space between them.
local function place(offset, wide, narrow, space)
  if offset == 0 then return 0 end
  local far = (wide + narrow) / 2 + space + (math.abs(offset) - 1) * (narrow + space)
  return offset < 0 and -far or far
end
-- Where a card that's new in the row starts: where it would have been.
local function came_from(index, wide, narrow, space)
  -- From off the screen is far enough: a jump over hundreds would start it
  -- past what a widget can be moved by.
  local far = math.ceil(seen_w / (narrow + space)) + 2
  return place(math.max(-far, math.min(far, index - (last_at or now_at))), wide, narrow, space)
end

-- The mark on the one that's on now (calm: it only fades in, with the card).
local function current_badge(calm)
  return Row {
    height = 30, radius = style.round(15), padding = { 0, 12 }, gap = 6, align = "center",
    background = style.inverse,
    enter = { opacity = 0, scale = not calm and 0.8 or nil },
    animate = { opacity = calm and arrive or soft, scale = style.slide },
    Icon { icons.check, size = 15, weight = 600, color = style.on_inverse },
    Text { "Current", font = font .. ":semibold", size = 12, color = style.on_inverse },
  }
end

-- The mark on a video, in the corner under its picture (small: without the
-- word; calm: as the badge's).
local function video_mark(w, small, calm)
  if not is_video(w) then return nil end
  return Column {
    id = "video-mark", self = "stretch", padding = small and 8 or 14, align = "start", justify = "end",
    enter = calm and { opacity = 0 } or nil, animate = calm and { opacity = arrive } or nil,
    Row {
      height = small and 22 or 26, radius = style.round(13), padding = small and { 0, 4 } or { 0, 10, 0, 6 }, gap = 3,
      align = "center", background = callia.alpha(style.inverse, 0.85),
      Icon { icons.video, size = small and 14 or 17, fill = 1, color = style.on_inverse },
      not small and Text { "Video", font = font .. ":semibold", size = 12, color = style.on_inverse } or nil,
    },
  }
end

-- One wallpaper: the card when selected, a leaning strip otherwise.
local function item(w, offset, index)
  local chosen = offset == 0
  local distance = math.abs(offset)
  local thumb = thumbnail(w.path)
  local current = is_current(w)
  local on = chosen and flipped.value == w.path
  local radius = style.round(chosen and 26 or 16)
  return Box {
    id = w.path,
    width = chosen and card_w or strip_w,
    height = chosen and card_h or strip_h - distance * 10,
    tilt = chosen and 0 or (offset < 0 and lean or -lean),
    perspective = 900,
    translate_x = place(offset, card_w, strip_w, gap),
    opacity = chosen and 1 or distance <= side and faded(math.max(0.25, 1 - distance * 0.12)) or 0,
    cursor = distance <= side and "pointer" or nil,
    on_hover = distance <= side and video_hover(w) or nil,
    on_click = function(b)
      if chosen and b == "right" then flip(w)
      elseif chosen then apply(w)
      elseif distance <= side or moving then selected.value = index
      else close() end
    end,
    hovered = not chosen and distance <= side and { opacity = 1 } or nil,
    enter = { opacity = 0, translate_x = came_from(index, card_w, strip_w, gap) },
    exit = { opacity = 0 },
    animate = {
      width = glide, height = glide, tilt = glide, translate_x = glide, opacity = glide,
    },
    face(on, true, {
    radius = radius, clip = true, background = container,
    ring = chosen and 2.5 or 0, ring_color = primary, ring_gap = snug,
    shadow = style.shadow_high, -- The same on all: a shadow can't animate, so a change of it would jump.
    animate = { radius = glide, ring = glide },
    thumb and Image { thumb, self = "stretch", fit = "cover", enter = { opacity = 0 }, animate = { opacity = soft } }
      or Icon { icons.image, size = chosen and 40 or 18, color = on_variant },
    moving_picture(w),
    video_mark(w, not chosen, chosen),
    -- The one that's on now.
    chosen and current and Column {
      self = "stretch", padding = 14, align = "start", justify = "start",
      current_badge(true),
    } or nil,
    chosen and flip_button(w, false, true) or nil,
    }),
    chosen and face(on, false, {
      radius = radius, clip = true, background = container, shadow = style.shadow_high,
      ring = 2.5, ring_color = primary, ring_gap = snug,
      back(w, card_w, card_h),
    }) or nil,
  }
end

local function none(height)
  local plain = plain_background()
  local title, text = "No wallpapers match", "Escape clears the search"
  if web() then
    local state, why = online.status()
    local label = online.sources[source.value].label
    if state == "error" then title, text = label .. " didn't work", why
    elseif state == "loading" or typing or online.has_more() then title, text = "Searching " .. label, "A moment"
    else title, text = "Nothing on " .. label, query.value ~= "" and "Try other words" or "Type to search" end
  elseif not wallpaper.list()[1] then
    title, text = "No wallpapers found", "picker.conf's [browser] directories has none"
  end
  return Box { height = height, justify = "center", align = "center", Column {
    id = "none", gap = 8, align = "center", justify = "center",
    padding = plain and { 24, 32 } or 0, radius = style.round(22), background = plain and style.container or nil,
    enter = { opacity = 0 },
    Text { title, font = font .. ":semibold", size = 18, color = on_surface },
    Text { text, font = font, size = 13, color = on_variant },
  } }
end

local function accordion()
  local list = matches()
  if #list == 0 then return none(card_h) end
  local at = math.max(1, math.min(#list, selected.value))
  choose(at)
  local items = {}
  for offset = -side - spare, side + spare do
    local w = list[at + offset]
    if w then items[#items + 1] = item(w, offset, at + offset) end
  end
  return Box {
    id = "accordion", width = card_w + 2 * side * (strip_w + gap), height = card_h + 20,
    justify = "center", align = "center",
    on_click = function() if not moving then close() end end, -- Between two cards.
    on_scroll = function(down, right)
      local by = (down ~= 0 and down) or right or 0
      if by ~= 0 then move(by > 0 and 1 or -1) end
    end,
    items,
  }
end

-- One wallpaper on the wall: its tile (a small thumbnail), a check on the
-- one that's on now, and on the chosen one a ring that travels from the
-- last chosen.
local tile_radius = style.round(14)
local function tile(w, index, width, chosen)
  local thumb = thumbnail(w.path, "tile")
  return Box {
    id = "tile:" .. w.path, width = width, height = wall_height, cursor = "pointer",
    hovered = { scale = 1.02 }, pressed = { scale = 0.95 },
    animate = { scale = style.quick },
    on_hover = video_hover(w),
    on_click = function(b)
      if chosen and b == "right" then flip(w)
      elseif chosen then apply(w) else selected.value = index end
    end,
    face(chosen and flipped.value == w.path, true, {
      radius = tile_radius, clip = true, background = container,
      justify = "center", align = "center",
      thumb and Image { thumb, self = "stretch", fit = "cover", enter = { opacity = 0 }, animate = { opacity = soft } }
        or Icon { icons.image, size = 22, color = on_variant },
      moving_picture(w),
      video_mark(w),
      is_current(w) and Column {
        self = "stretch", padding = 8, align = "start", justify = "start",
        Box { width = 26, height = 26, shape = "circle", background = style.inverse, justify = "center", align = "center",
              Icon { icons.check, size = 16, weight = 600, color = style.on_inverse } },
      } or nil,
      chosen and flip_button(w, true) or nil,
    }),
    chosen and face(flipped.value == w.path, false, {
      radius = tile_radius, clip = true, background = container,
      back(w, width, wall_height),
    }) or nil,
    chosen and Box { travel = "wallpapers:ring", self = "stretch", radius = tile_radius, ring = 2.5,
                     ring_color = primary, ring_gap = snug } or nil,
  }
end

-- A row of the wall, as the Scroll asks for it (the same function each build).
local at_end = false -- A row can't ask for a page itself, as it's being built.
callia.every(0.3, function()
  if at_end and open.value and web() then online.more() end
  at_end = false
end)
local function wall_row(row, r)
  -- Scrolled to the end: the web has more.
  if web() and memo.rows and r >= #memo.rows - 1 then at_end = true end
  local chosen = selected.value
  local t = { gap = wall_gap, height = wall_height,
              enter = style.stagger_from,
              animate = style.stagger(math.max(1, math.min(8, math.abs(r - opened_row) + 1)), {}) }
  for k, w in ipairs(row.items) do
    local index = row.first + k - 1
    t[#t + 1] = tile(w, index, row.widths[k], index == chosen)
  end
  return Row(t)
end
local function wall_key(row) return row.items[1].path end

local function wall()
  local list = matches()
  local width, height = wall_size()
  if #list == 0 then return Box { width = width, height = height, none(height) } end
  local layout = wall_layout(list, width)
  local r = layout.where[math.max(1, math.min(#list, selected.value))] or 1
  return Scroll {
    id = "wall", width = width, height = height, gap = wall_gap,
    items = layout.rows, row = wall_row, row_height = wall_height, key = wall_key,
    start = r, follow = r,
    on_click = function() end, -- A click between tiles doesn't close the picker.
  }
end

-- Sand: the chosen one large, its picture changing in sand from the one
-- shown before (bloom: the old one's grains stream out as the new one's
-- stream in, with no way to face, as the strip moves either way); under it a strip of the ones either side, the chosen ringed.
local sand_side = 4        -- Tiles each side in the strip.
local sand_seconds = 1.4   -- The card's change.
local sand_shown, sand_from = nil, nil -- The path on the card, and the one before it.

local function sand_size()
  wall_size()
  local width = math.floor(math.min(seen_w * 0.55, 1000, (seen_h - 360) * 16 / 9))
  return width, math.floor(width * 9 / 16)
end

local function sand_tile(w, index, chosen, tw, th)
  local thumb = thumbnail(w.path, "tile")
  return Box {
    id = "sand-tile:" .. w.path, width = tw, height = th, cursor = "pointer",
    opacity = chosen and 1 or faded(0.7),
    hovered = { scale = 1.02, opacity = 1 }, pressed = { scale = 0.95 },
    enter = { opacity = 0, scale = 0.8 }, exit = { opacity = 0, scale = 0.8 },
    animate = { scale = style.quick, opacity = soft, position = slide },
    on_hover = not chosen and video_hover(w) or nil, -- The chosen one moves on the card.
    on_click = function() if chosen then apply(w) else selected.value = index end end,
    Box {
      self = "stretch", radius = style.round(12), clip = true, background = container,
      justify = "center", align = "center",
      thumb and Image { thumb, self = "stretch", fit = "cover", enter = { opacity = 0 }, animate = { opacity = soft } }
        or Icon { icons.image, size = 18, color = on_variant },
      not chosen and moving_picture(w) or nil,
      video_mark(w, true),
    },
    chosen and Box { travel = "wallpapers:sand-ring", self = "stretch", radius = style.round(12), ring = 2.5,
                     ring_color = primary, ring_gap = snug } or nil,
  }
end

local function sand()
  local list = matches()
  local cw, ch = sand_size()
  local th = math.floor(ch * 0.17)
  local tw = math.floor(th * 16 / 10)
  if #list == 0 then return none(ch + th + 24) end
  local at = math.max(1, math.min(#list, selected.value))
  local w = list[at]
  local thumb = thumbnail(w.path)
  if thumb and sand_shown ~= w.path then
    -- A new one on the card: from the picture there before (still its thumbnail).
    sand_from = sand_shown and thumbnail(sand_shown) or nil
    sand_shown = w.path
  end
  local from = sand_from ~= thumb and sand_from or nil
  local on = flipped.value == w.path
  local radius = style.round(26)
  local picture
  if thumb then
    picture = Image {
      thumb, id = "sand:" .. w.path, self = "stretch", fit = "cover", radius = radius,
      previous = from, transition = "bloom",
      enter = from and { progress = 0 } or { opacity = 0 },
      animate = from and { progress = ease { duration = sand_seconds, curve = "linear" } } or { opacity = soft },
    }
  elseif sand_shown and thumbnail(sand_shown) then
    -- The next one's picture is still being read: the last stays till it comes.
    picture = Image { thumbnail(sand_shown), id = "sand:" .. sand_shown, self = "stretch", fit = "cover",
                      radius = radius }
  else
    picture = Icon { icons.image, size = 40, color = on_variant }
  end
  local card = Box {
    id = "sand-card", width = cw, height = ch, cursor = "pointer",
    on_click = function(b) if b == "right" then flip(w) else apply(w) end end,
    face(on, true, {
      radius = radius, clip = true, background = container,
      ring = 2.5, ring_color = primary, ring_gap = snug, shadow = style.shadow_high,
      justify = "center", align = "center",
      picture,
      moving_picture(w, { radius = radius }),
      video_mark(w),
      is_current(w) and Column {
        self = "stretch", padding = 14, align = "start", justify = "start",
        Row {
          height = 30, radius = style.round(15), padding = { 0, 12 }, gap = 6, align = "center",
          background = style.inverse,
          enter = { opacity = 0, scale = 0.8 }, animate = { opacity = soft, scale = style.slide },
          Icon { icons.check, size = 15, weight = 600, color = style.on_inverse },
          Text { "Current", font = font .. ":semibold", size = 12, color = style.on_inverse },
        },
      } or nil,
      flip_button(w),
    }),
    face(on, false, {
      radius = radius, clip = true, background = container, shadow = style.shadow_high,
      ring = 2.5, ring_color = primary, ring_gap = snug,
      back(w, cw, ch),
    }),
  }
  local strip = { gap = 10, height = th, align = "center" }
  for k = -sand_side, sand_side do
    local v = list[at + k]
    strip[#strip + 1] = v and sand_tile(v, at + k, k == 0, tw, th) or Box { width = tw, height = 1 }
  end
  return Column {
    id = "sand", gap = 24, align = "center",
    on_click = function() end, -- A click beside them doesn't close the picker.
    on_scroll = function(down, right)
      local by = (down ~= 0 and down) or right or 0
      if by ~= 0 then move(by > 0 and 1 or -1) end
    end,
    card,
    Row(strip),
  }
end

-- The badge on the one that's on now.
-- Slant: slices leaning to one side, edge to edge, the chosen one wide in
-- the middle. Only the edges lean: in each slice the picture is leaned back
-- upright, in a box wide enough to reach both its corners.
local slant_angle = 6
local slice_w = 76
local odd = 1.35 -- A picture this many times wider or taller than the card is shown whole.

local function slant_size()
  wall_size()
  local height = math.floor(math.min(seen_h - 330, seen_w * 0.27, 560))
  return math.floor(height * 1.72), height
end

-- A picture of another shape, whole over itself blurred.
local function whole(w, thumb, width, height, over)
  local a = w.width and w.height and w.height > 0 and w.width / w.height or 16 / 9
  local pw = math.min(width * 0.94, height * 0.94 * a)
  local soft_image = thumbnail(w.path, true)
  return {
    soft_image and Image { soft_image, self = "stretch", fit = "cover" } or nil,
    Box { self = "stretch", background = callia.alpha(style.scrim, 0.25) },
    Box { width = math.floor(pw), height = math.floor(pw / a), radius = style.round(6), clip = true,
          shadow = style.shadow_high, Image { thumb, self = "stretch", fit = "cover" }, over },
  }
end

local function slice(w, offset, index, cw, height, each)
  local chosen = offset == 0
  local thumb = thumbnail(w.path)
  local lean_w = math.ceil(math.tan(math.rad(slant_angle)) * height) -- What the lean takes on each side, both halves.
  local width = chosen and cw or slice_w
  local a = w.width and w.height and w.height > 0 and w.width / w.height
  local shape_off = a and math.max(a / (cw / height), (cw / height) / a) or 1
  local on = chosen and flipped.value == w.path
  local distance = math.abs(offset)
  return Box {
    id = "slice:" .. w.path, width = width, height = height, skew_x = -slant_angle, clip = true,
    justify = "center", align = "center", background = container, cursor = distance <= each and "pointer" or nil,
    translate_x = place(offset, cw, slice_w, 0),
    opacity = distance <= each and faded(math.max(0, 1 - (distance / 9) ^ 1.6)) or 0,
    hovered = not chosen and distance <= each and { opacity = 1 } or nil,
    enter = { opacity = 0, translate_x = came_from(index, cw, slice_w, 0) }, exit = { opacity = 0 },
    animate = { width = glide, translate_x = glide, opacity = glide },
    on_hover = distance <= each and video_hover(w) or nil,
    on_click = function(b)
      if chosen and b == "right" then flip(w)
      elseif chosen then apply(w)
      elseif distance <= each or moving then selected.value = index
      else close() end
    end,
    Box {
      width = width + lean_w, height = height, skew_x = slant_angle, justify = "center", align = "center",
      animate = { width = glide },
      thumb and Image { thumb, id = "fill", self = "stretch", fit = "cover", enter = { opacity = 0 },
                        animate = { opacity = soft } }
        or Icon { icons.image, size = chosen and 40 or 18, color = on_variant },
      thumb and chosen and shape_off > odd and Box {
        id = "whole", self = "stretch", justify = "center", align = "center",
        enter = { opacity = 0 }, exit = { opacity = 0 }, animate = { opacity = glide },
        whole(w, thumb, cw - lean_w, height, moving_picture(w)),
      } or nil,
      not (chosen and shape_off > odd) and moving_picture(w) or nil,
      -- The others a little darker, so the chosen one stands out.
      Box { self = "stretch", background = callia.alpha(theme.scrim, chosen and 0 or 0.22), animate = { background = glide } },
      chosen and Box {
        id = "over", self = "stretch", padding = { 0, lean_w },
        is_current(w) and Column { self = "stretch", padding = 14, align = "start", justify = "start",
                                              current_badge(true) } or nil,
        video_mark(w, false, true),
        flip_button(w, false, true),
      } or nil,
      not chosen and video_mark(w, true) or nil, -- The slice's foot starts at this box's corner.
      on and Box {
        id = "back", self = "stretch", background = container, enter = { opacity = 0 }, exit = { opacity = 0 },
        animate = { opacity = soft },
        thumbnail(w.path, true) and Image { thumbnail(w.path, true), self = "stretch", fit = "cover" } or nil,
        Box { self = "stretch", background = callia.alpha(container, 0.72) },
        Box { self = "stretch", padding = { 0, lean_w }, back(w, cw - lean_w, height, true) },
      } or nil,
    },
  }
end

local function slant()
  local list = matches()
  local cw, height = slant_size()
  if #list == 0 then return none(height) end
  local at = math.max(1, math.min(#list, selected.value))
  local each = math.max(2, math.min(8, math.ceil((seen_w - cw) / 2 / slice_w)))
  choose(at)
  local slices, rings = {}, {}
  for offset = -each - spare, each + spare do
    local w = list[at + offset]
    if w then
      slices[#slices + 1] = slice(w, offset, at + offset, cw, height, each)
      -- Its ring, over them all so no slice covers it, moving as it does.
      rings[#rings + 1] = Box {
        id = "ring:" .. w.path, width = offset == 0 and cw or slice_w, height = height, skew_x = -slant_angle,
        ring = offset == 0 and 2.5 or 0, ring_color = primary, ring_gap = snug,
        translate_x = place(offset, cw, slice_w, 0),
        enter = { translate_x = came_from(at + offset, cw, slice_w, 0) },
        animate = { width = glide, translate_x = glide, ring = glide },
      }
    end
  end
  return Box {
    id = "slant", width = seen_w, height = height, justify = "center", align = "center",
    on_scroll = function(down, right)
      local by = (down ~= 0 and down) or right or 0
      if by ~= 0 then move(by > 0 and 1 or -1) end
    end,
    slices,
    rings,
  }
end

-- Pop-out: the chosen one in a frame, what's in front in it on a layer of
-- its own over the frame, a little larger, so it rises above the frame's top
-- edge. The frame starts lower than the picture does, below the top of what
-- stands out. One the picture's own top cuts off stays inside the frame.
local pointed_x, pointed_y = state(0), state(0) -- The pointer from the middle of the screen, -1 to 1.
local pop_tick = state(0)
local pop_missing = false
callia.every(2, function()
  -- Detection may be at work on the ones shown: asked again until it's done.
  if open.value and pop_missing and picker_style() == "pop" then pop_tick.value = pop_tick.value + 1 end
end)
local function point(x, y)
  if picker_style() ~= "pop" or theme.reduced_motion then return end
  local function near(v) return math.floor(math.max(-1, math.min(1, v)) * 40 + 0.5) / 40 end
  pointed_x.value, pointed_y.value = near(x / seen_w * 2 - 1), near(y / seen_h * 2 - 1)
end
local drift = spring { stiffness = 120, damping = 22 }

-- The card's size at the picture's own shape.
local function pop_size(w)
  local a = math.max(0.7, math.min(2.4, shape(w)))
  local most_w, most_h = math.min(seen_w * 0.5, 1000), math.min(seen_h - 430, 600)
  local width = math.min(most_w, most_h * a)
  return math.floor(width), math.floor(width / a)
end

local function pop_card(w, offset, index, x)
  local chosen = offset == 0
  local cw, ch = pop_size(w)
  local thumb = thumbnail(w.path)
  local behind, front, top
  if math.abs(offset) <= 1 then
    behind, front, top = wallpaper.layers(w.path)
    if not front then pop_missing = true end
  end
  local radius = style.round(26)
  -- How much of the picture is above the frame.
  local over = front and top > 0.015 and top < 0.36 and top + 0.12 or 0
  local frame_h = math.floor(ch * (1 - over))
  local above = over > 0 and math.floor(ch * 0.12) or 0 -- Room over the card for what's drawn larger.
  local on = chosen and flipped.value == w.path
  -- Beside the middle the layers are apart already, and come together as a card arrives.
  local apart = -offset * 14
  return Box {
    id = "pop:" .. w.path, width = cw, height = ch, justify = "center", align = "center",
    translate_x = x, scale = chosen and 1 or 0.6 ^ math.abs(offset),
    opacity = chosen and 1 or faded(math.abs(offset) == 1 and 0.75 or 0.35),
    origin_y = 0.62, cursor = "pointer",
    on_hover = video_hover(w),
    enter = { opacity = 0 }, exit = { opacity = 0 },
    animate = { translate_x = slide, scale = slide, opacity = soft },
    on_click = function(b)
      if chosen and b == "right" then flip(w)
      elseif chosen then apply(w) else selected.value = index end
    end,
    -- The frame, and the picture in it as big as the card, from the card's foot.
    Column {
      self = "stretch", justify = "end", align = "stretch",
      Box {
        id = "frame", height = frame_h, radius = radius, clip = true, background = container,
        ring = chosen and 2.5 or 0, ring_color = primary, ring_gap = snug,
        shadow = chosen and style.shadow_high or style.shadow,
        justify = "center", align = "center",
        animate = { height = slide, ring = soft },
        thumb and Box {
          width = cw, height = ch, translate_y = (frame_h - ch) / 2, animate = { translate_y = slide },
          Image {
            behind or thumb, id = behind and "behind" or "thumb", self = "stretch", fit = "cover",
            scale = front and 1.07 or 1,
            translate_x = function() return front and -(chosen and pointed_x.value or 0) * cw * 0.014 - apart * 0.3 or 0 end,
            translate_y = function() return front and -(chosen and pointed_y.value or 0) * ch * 0.012 or 0 end,
            enter = { opacity = 0 }, animate = { opacity = soft, translate_x = drift, translate_y = drift, scale = slide },
          },
          not front and moving_picture(w) or nil, -- With layers apart, the still.
        } or Icon { icons.image, size = 40, color = on_variant },
      },
    },
    -- What's in front, cut to the frame's foot and sides but not its top.
    front and Box {
      self = "stretch", justify = "center", align = "center",
      Box {
        id = "front", width = cw, height = ch + above, translate_y = -above / 2,
        radius = over > 0 and { 0, 0, radius, radius } or radius, clip = true,
        Column {
          self = "stretch", justify = "end", align = "center",
          Image {
            front, width = cw, height = ch, fit = "cover", origin_y = 1, scale = 1.07,
            translate_x = function() return (chosen and pointed_x.value or 0) * cw * 0.016 + apart end,
            enter = { opacity = 0 }, animate = { opacity = soft, translate_x = drift },
          },
        },
      },
    } or nil,
    chosen and Column {
      self = "stretch", justify = "end", align = "stretch",
      Box {
        id = "over", height = frame_h, enter = { opacity = 0 }, animate = { opacity = soft },
        is_current(w) and Column { self = "stretch", padding = 14, align = "start", justify = "start",
                                              current_badge() } or nil,
        video_mark(w),
        flip_button(w),
        on and Box { id = "back", self = "stretch", radius = radius, clip = true, background = container,
                     enter = { opacity = 0 }, exit = { opacity = 0 }, animate = { opacity = soft },
                     back(w, cw, frame_h) } or nil,
      },
    } or nil,
  }
end

-- Without detection it's a plain frame: where to get it.
local function pop_hint()
  local found = wallpaper.detection()
  if found.state ~= "none" and found.state ~= "error" then return nil end
  return Row {
    id = "pop-hint", height = 40, radius = style.round(20), padding = { 0, 18 }, gap = 8, align = "center",
    background = style.container, cursor = "pointer",
    hovered = { background = style.hover(style.container, on_surface) }, animate = { background = soft },
    on_click = function()
      if not open.value then return end
      callia.app("settings")
      close()
    end,
    Icon { "info", size = 17, color = on_variant },
    Text { "Nothing can stand out until subject detection is downloaded, in Settings under Wallpaper", font = font, size = 13,
           color = on_surface },
  }
end

local function pop()
  local _ = pop_tick.value
  local list = matches()
  local height = math.floor(math.min(seen_h - 430, 600)) + 30 -- And room for what rises above the frame.
  if #list == 0 then return none(height) end
  wall_size()
  pop_missing = false
  local at = math.max(1, math.min(#list, selected.value))
  local cards = {}
  local middle = pop_size(list[at])
  -- The farthest first, so the chosen one is drawn last, over them.
  for _, offset in ipairs { -3, 3, -2, 2, -1, 1, 0 } do
    local w = list[at + offset]
    if w then
      local x, side = 0, offset < 0 and -1 or 1
      for k = 1, math.abs(offset) do
        local v = list[at + side * k]
        local half = pop_size(v) * 0.6 ^ k / 2
        x = x + (k == 1 and middle / 2 or pop_size(list[at + side * (k - 1)]) * 0.6 ^ (k - 1) / 2) + 34 + half
      end
      cards[#cards + 1] = pop_card(w, offset, at + offset, x * side)
    end
  end
  return Column {
    gap = 18, align = "center",
    Box {
      id = "pop", width = seen_w, height = height, justify = "center", align = "center",
      on_click = close,
      on_scroll = function(down, right)
        local by = (down ~= 0 and down) or right or 0
        if by ~= 0 then move(by > 0 and 1 or -1) end
      end,
      cards,
    },
    pop_hint() or nil,
  }
end

-- A colour dot: a circle, or a cookie ringed when it's the filter.
local function dot(d)
  local on = colour.value == d[1]
  return Box {
    id = "dot-" .. d[1], width = 30, height = 30, justify = "center", align = "center",
    shape = on and "cookie9" or "circle", ring = on and 2.5 or 0, ring_color = primary,
    hovered = { scale = 1.02 }, pressed = { scale = 0.95 },
    animate = { scale = slide, ring = soft, shape = style.morph },
    cursor = "pointer",
    on_click = function() refilter(function() colour.value = (not on) and d[1] or nil end) end,
    Box { width = on and 20 or 18, height = on and 20 or 18, shape = on and "cookie9" or "circle",
          background = dot_colour(d), animate = { shape = style.morph, width = slide, height = slide } },
  }
end

-- The header's style buttons: the one in use filled.
local function style_button(name, label)
  local on = picker_style() == name
  return Box {
    id = "style:" .. name, width = 36, height = 36, radius = style.round(on and 12 or 18),
    justify = "center", align = "center", cursor = "pointer",
    background = on and style.secondary_container or style.clear,
    hovered = { background = on and style.secondary_container or callia.alpha(on_surface, 0.08) },
    pressed = { scale = 0.95 },
    animate = { background = soft, radius = style.quick, scale = style.quick },
    on_click = function() if not on then conf.set(conf.path, "wallpapers", "style", name) end end,
    ui.tooltip { label, Icon { icons[name], size = 20, fill = on and 1 or 0,
                               color = on and style.on_secondary_container or on_variant } },
  }
end

-- Where they're from: the library, or a search on the web.
local function source_button(name, label)
  local on = source.value == name
  return Box {
    id = "source:" .. name, width = 36, height = 36, radius = style.round(on and 12 or 18),
    justify = "center", align = "center", cursor = "pointer",
    background = on and style.secondary_container or style.clear,
    hovered = { background = on and style.secondary_container or callia.alpha(on_surface, 0.08) },
    pressed = { scale = 0.95 },
    animate = { background = soft, radius = style.quick, scale = style.quick },
    on_click = function() go_to(name) end,
    ui.tooltip { label, Icon { icons[name], size = 20, fill = on and 1 or 0,
                               color = on and style.on_secondary_container or on_variant } },
  }
end

-- After them: the settings, in a window of their own. The picker closes, as
-- it would cover it.
local function settings_button()
  return Box {
    id = "settings", width = 36, height = 36, radius = style.round(18), justify = "center", align = "center",
    cursor = "pointer", background = style.clear,
    hovered = { background = callia.alpha(on_surface, 0.08) }, pressed = { scale = 0.95 },
    animate = { background = soft, scale = style.quick },
    on_click = function()
      if not open.value then return end
      callia.app("settings")
      close()
    end,
    ui.tooltip { "Settings", Icon { icons.settings, size = 20, color = on_variant } },
  }
end

-- The display it's chosen for, with more than one: a click goes to the next.
local function display_button()
  if not choosing() then return nil end
  local name = target_display()
  return Box {
    id = "display", height = 36, radius = style.round(18), padding = { 0, 12 }, justify = "center", align = "center",
    cursor = "pointer", background = style.secondary_container,
    hovered = { background = style.hover(style.secondary_container, style.on_secondary_container) },
    pressed = { scale = 0.95 }, animate = { background = soft, scale = style.quick },
    on_click = next_display,
    ui.tooltip { name and "Set on this display; the next (Ctrl+D)" or "Set on every display; the next (Ctrl+D)",
      Row { gap = 6, align = "center",
        Icon { name and icons.display or icons.displays, size = 18, color = style.on_secondary_container },
        Text { name or "All displays", font = font .. ":semibold", size = 13, color = style.on_secondary_container } } },
  }
end

local function controls()
  local row = {}
  for _, d in ipairs(dots) do row[#row + 1] = dot(d) end
  return Row {
    id = "controls", gap = 16, height = 52, padding = { 0, 10 }, radius = style.round(26), align = "center",
    background = style.container,
    shadow = style.shadow,
    on_click = function() end,
    Row { gap = 2, source_button("library", "Your wallpapers (Ctrl+1)"), source_button("wallhaven", "Wallhaven (Ctrl+2)"),
          source_button("steam", "Videos on Steam's Workshop (Ctrl+3)") },
    Box { width = 1, height = 22, background = callia.alpha(on_surface, 0.12) },
    Icon { icons.search, size = 18, color = on_variant },
    Box {
      width = 220, align = "center",
      Input {
        id = "query", width = 220, size = 15, font = font,
        value = function() return query.value end,
        placeholder = web() and "Search " .. online.sources[source.value].label or "Type to search",
      },
      -- Over it, so a click doesn't focus it: the picker takes the keys (on_key),
      -- and the arrows always move it. Focused, what's typed would stay in it.
      Box { id = "query-cover", self = "stretch", cursor = "text", on_click = function() end },
    },
    Box { width = 1, height = 22, background = callia.alpha(on_surface, 0.12) },
    source.value ~= "steam" and Row { gap = 4, row } or nil,
    source.value ~= "steam" and Box { width = 1, height = 22, background = callia.alpha(on_surface, 0.12) } or nil,
    Row { gap = 2, style_button("accordion", "Accordion"), style_button("slant", "Slant"),
          style_button("wall", "Wall"), style_button("sand", "Sand"), style_button("pop", "Pop-out") },
    Box { width = 1, height = 22, background = callia.alpha(on_surface, 0.12) },
    Row { gap = 8, align = "center", display_button, settings_button() },
  }
end

local function caption()
  local list = matches()
  local w = list[math.max(1, math.min(#list, selected.value))]
  if not w then return Box { height = 40 } end
  local count = selected.value .. " of " .. #list
  if web() then
    local way = online.way(w)
    count = online.note() or count .. (online.has_more() and "+" or "") .. "  ·  "
      .. (online.current(w) and "On your desktop: Enter closes" or way == "have" and "In your library: Enter sets it" or way == "download" and "Enter downloads and sets it"
          or "Enter opens its page: downloading it takes Steam")
  end
  return Row {
    id = "caption", gap = 10, align = "center", height = 40, padding = { 0, 18 }, radius = style.round(20),
    background = style.container,
    Text { title_of(w), font = font .. ":semibold", size = 15, color = on_surface, max_width = 420, wrap = true,
           max_lines = 1 },
    Text { count, font = font, size = 12, color = on_variant },
  }
end

-- Behind it all: the selected wallpaper, blurred and darkened; or nothing,
-- and the desktop shows through.
local function backdrop()
  if plain_background() then return nil end
  local list = matches()
  local w = list[math.max(1, math.min(#list, selected.value))]
  local soft_image = w and thumbnail(w.path, true)
  return Box {
    id = "backdrop", self = "stretch", background = style.scrim,
    enter = { opacity = 0 }, exit = { opacity = 0 },
    animate = { opacity = style.fade },
    soft_image and Image {
      soft_image, id = "soft:" .. w.path, self = "stretch", fit = "cover", opacity = 0.75,
      enter = { opacity = 0 }, exit = { opacity = 0 },
      animate = { opacity = style.fade },
    } or nil,
    Box { self = "stretch", background = callia.alpha(style.scrim, 0.5) },
  }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = -1, -- The whole screen, the bars' part too.
  -- [wallpapers] display: a display's name, or focused; the focused one while it isn't connected.
  output = function()
    local wanted = conf.get("wallpapers", "display", "focused")
    for _, display in ipairs(callia.displays()) do
      if display.name == wanted then return wanted end
    end
    return "focused"
  end,
  keyboard = "exclusive",
  namespace = "callia-wallpapers",
  visible = function() return open.value end,
  on_key = on_key,

  backdrop,

  -- The whole of it in the middle of the screen; a click beside it closes.
  Box {
    self = "stretch", justify = "center", align = "center",
    on_click = close,
    on_motion = point,
    cursor = "default",
    Column {
      align = "center", gap = 26,
      enter = modal.enter, exit = modal.exit, animate = modal.animate,
      controls,
      function()
        local now = picker_style()
        return now == "wall" and wall() or now == "sand" and sand() or now == "slant" and slant()
          or now == "pop" and pop() or accordion()
      end,
      caption,
    },
  },
}
