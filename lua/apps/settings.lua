-- The picker's settings: callia-picker app settings, or the gear in the
-- picker. Six pages (Picker, Wallpaper, Displays, Library, Appearance, Motion) in a
-- window with a title bar of its own. Each control writes picker.conf as it's
-- changed, keeping its comments; an open picker and the wallpaper follow.
--
--   Tab, Shift+Tab   through the controls      Ctrl+1 to Ctrl+6   the pages
--   Escape           close the font list       Ctrl+W, Ctrl+Q     close
--
-- Saving picker.conf runs this file again: what has to last is in callia.keep.

local ui = require "ui"
local conf = require "conf"
local transitions = require "transitions"

local home = os.getenv("HOME") or ""

-- picker.conf as a state: a binding that reads a key builds again when it changes.
local text = files.read(conf.path)
local function get(section, key, default) return conf.value(conf.parse(text.value), section, key, default) end
local function set(section, key, value)
  if not conf.set(conf.path, section, key, value) then callia.log("can't write " .. conf.path) end
end

local function quote(s) return "'" .. tostring(s):gsub("'", "'\\''") .. "'" end
local function trim(s) return (s:gsub("^%s+", ""):gsub("%s+$", "")) end
local function format(value) return (string.format("%.2f", value):gsub("0+$", ""):gsub("%.$", "")) end
local function percent(value) return math.floor(value * 100 + 0.5) .. "%" end

local page = callia.keep("page", "picker")
local picking = callia.keep("picking", false) -- The font list is open.
local font_search = callia.keep("font_search", "")

-- The window's parts. Narrow, the sidebar is a rail of icons.
local function narrow() return (screen.width or 880) < 760 end
local function sidebar_width() return narrow() and 88 or 208 end
local function sheet_width() return 280 end
local function page_width()
  local width = (screen.width or 880) - sidebar_width() - 24 - 48 -- The gaps beside the page, and its padding.
  return math.max(300, width - (picking.value and not narrow() and sheet_width() + 12 or 0))
end

-- Undo: what a Reset or a removed folder took, as picker.conf was, offered for a while.
local undo_text = callia.keep("undo_text", nil)
local undo_said = callia.keep("undo_said", nil)
local undo_timer
local function undo_close()
  if undo_timer then undo_timer:stop() undo_timer = nil end
  undo_said.value, undo_text.value = nil, nil
end
local function undo_wait()
  if undo_timer then undo_timer:stop() end
  undo_timer = callia.after(8, undo_close)
end
if undo_said.value then undo_wait() end
-- said, with Undo when undoable (call it before the change).
local function say(said, undoable)
  undo_text.value = undoable and (conf.read(conf.path) or "") or nil
  undo_said.value = said
  undo_wait()
end

-- Rows

local function switch_row(t)
  return function()
    local on = t.on()
    return ui.row { id = t.id, title = t.title, leading = t.icon,
                    subtitle = type(t.subtitle) == "function" and t.subtitle(on) or t.subtitle,
                    trailing = ui.switch { id = t.id .. ":switch", on = on, on_change = t.set } }
  end
end

-- What's beside its title on a wide page goes under it on a narrow one.
local function wide_row(t, control, width)
  if page_width() >= width + 260 then
    return ui.row { id = t.id, title = t.title, leading = t.icon, subtitle = t.subtitle, trailing = control }
  end
  return Column { id = t.id, align = "stretch",
                  ui.row { title = t.title, leading = t.icon, subtitle = t.subtitle },
                  Row { padding = { 0, 16, 12, 16 }, control } }
end

local function choice_row(t)
  return function()
    return wide_row({ id = t.id, title = t.title, icon = t.icon,
                      subtitle = type(t.subtitle) == "function" and t.subtitle() or t.subtitle },
                    ui.segmented { id = t.id .. ":choice", value = tostring(t.value()), options = t.options,
                                   on_change = t.set }, t.width or 300)
  end
end

-- Written once the slider has rested; until then it shows where it was dragged.
local pending = {}
local function slider_row(t)
  local live = state(nil)
  callia.on_change(function() return text.value or "" end, function() live.value = nil end)
  return function()
    local value = live.value or t.value()
    local span = t.high - t.low
    return wide_row({ id = t.id, title = t.title, icon = t.icon, subtitle = t.describe(value) }, ui.slider {
      id = t.id .. ":slider", width = 200, step = (t.step or 0.01) / span, value = (value - t.low) / span,
      bubble = function(fraction) return (t.bubble or format)(t.low + fraction * span) end,
      on_change = function(fraction)
        local v = t.low + fraction * span
        live.value = v
        if pending[t.id] then pending[t.id]:stop() end
        pending[t.id] = callia.after(0.25, function() pending[t.id] = nil t.set(v) end)
      end,
    }, 200)
  end
end

-- Cells into rows of cols.
local function grid_of(cells, cols, gap)
  local rows, row = { gap = gap, align = "start" }, nil
  for i, cell in ipairs(cells) do
    if (i - 1) % cols == 0 then row = { gap = gap, align = "stretch" } rows[#rows + 1] = row end
    row[#row + 1] = cell
  end
  for i, r in ipairs(rows) do rows[i] = Row(r) end
  return Column(rows)
end

-- Picker: the style, each drawn small with your own wallpapers.

local styles = {
  { "accordion", "Accordion", "Each a strip, the chosen one open in the middle" },
  { "slant", "Slant", "Slanted slices, the chosen one open wide" },
  { "wall", "Wall", "Rows of tiles at their own shapes; for big folders" },
  { "sand", "Sand", "One large card, changing in sand" },
  { "pop", "Pop-out", "What's in front stands out of its frame" },
}

-- The nth wallpaper as a tile of w by h, a plain one where there's none.
local function tile(n, w, h, options)
  options = options or {}
  local list = wallpaper.list()
  local entry = #list > 0 and list[(n - 1) % #list + 1]
  local image = entry and wallpaper.thumbnail(entry.path, "tile")
  return Box {
    width = w, height = h, radius = style.round(options.radius or 4), clip = true,
    background = style.secondary_container,
    image and Image { image, self = "stretch", fit = "cover" } or nil,
  }
end

local function miniature(name, w, h)
  if name == "accordion" then
    local row = { gap = 3, align = "center" }
    for i = -4, 4 do
      row[#row + 1] = i == 0 and tile(5, w * 0.42, h * 0.74, { radius = 7 }) or tile(i + 5, w * 0.03, h * 0.64)
    end
    return Row(row)
  elseif name == "slant" then
    local row = { height = h * 0.66 }
    for i = -4, 4 do
      local width = math.floor(i == 0 and w * 0.42 or w * 0.07)
      row[#row + 1] = Box { width = width, height = h * 0.66, skew_x = -8, clip = true, justify = "center", align = "center",
                            Box { width = width + h * 0.1, height = h * 0.66, skew_x = 8,
                                  tile(i + 5, width + h * 0.1, h * 0.66, { radius = 0 }) } }
    end
    return Row(row)
  elseif name == "pop" then
    -- The first wallpapers detection has seen, the frame below what stands out.
    for i, entry in ipairs(wallpaper.list()) do
      if i > 12 then break end
      local behind, front, top = wallpaper.layers(entry.path)
      if front and top > 0.04 and top < 0.36 then
        local a = math.max(1, math.min(2, (entry.width or 16) / (entry.height or 9)))
        local ph = math.floor(math.min(h * 0.86, w * 0.6 / a))
        local pw, frame = math.floor(ph * a), math.floor(ph * (1 - (top + 0.12)))
        return Box { width = pw, height = ph,
          Column { self = "stretch", justify = "end", align = "stretch",
            Box { height = frame, radius = style.round(8), clip = true, justify = "center", align = "center",
                  Box { width = pw, height = ph, translate_y = (frame - ph) / 2,
                        Image { behind, self = "stretch", fit = "cover" } } } },
          Image { front, self = "stretch", fit = "cover", origin_y = 1, scale = 1.04 } }
      end
    end
    return Row { gap = 5, align = "center", tile(4, w * 0.16, h * 0.34), tile(5, w * 0.46, h * 0.66, { radius = 8 }),
                 tile(6, w * 0.16, h * 0.34) }
  elseif name == "wall" then
    local column, n = { gap = 3 }, 0
    for _, widths in ipairs { { 0.34, 0.2, 0.3 }, { 0.2, 0.36, 0.28 }, { 0.3, 0.3, 0.24 } } do
      local row = { gap = 3 }
      for _, part in ipairs(widths) do n = n + 1 row[#row + 1] = tile(n, w * part, h * 0.25) end
      column[#column + 1] = Row(row)
    end
    return Column(column)
  end
  local strip = { gap = 3 }
  for i = 1, 5 do strip[#strip + 1] = tile(i, w * 0.12, h * 0.14) end
  return Column { gap = 5, align = "center", tile(3, w * 0.56, h * 0.6, { radius = 7 }), Row(strip) }
end

local function picker_page()
  return {
    function()
      local chosen = get("wallpapers", "style", "accordion")
      local known = false
      for _, s in ipairs(styles) do known = known or s[1] == chosen end
      if not known then chosen = "accordion" end -- As the picker does.
      local gap = 12
      -- All side by side, three then two, or one over another.
      local cols = page_width() >= #styles * 180 and #styles or page_width() >= 540 and 3 or 1
      local cell_w = math.floor((page_width() - gap * (cols - 1)) / cols)
      local cells = {}
      for _, s in ipairs(styles) do
        local on = s[1] == chosen
        local background = on and style.secondary_container or style.container
        local ink = on and style.on_secondary_container or style.on_surface
        local picture_h = math.floor(math.min(280, cell_w * 0.5))
        cells[#cells + 1] = Column {
          id = "style:" .. s[1], width = cell_w, radius = style.round(22), padding = 10, gap = 10, align = "stretch",
          cursor = "pointer", background = background, ring = on and 2.5 or 0,
          hovered = { background = style.hover(background, ink) }, pressed = style.squeeze(22, 0.98),
          animate = { background = style.soft, ring = style.soft, scale = style.quick, radius = style.quick },
          on_click = function() if not on then set("wallpapers", "style", s[1]) end end,
          Box { height = picture_h, radius = style.round(14), clip = true, background = style.container_lowest,
                justify = "center", align = "center", miniature(s[1], cell_w - 20, picture_h) },
          Column { padding = { 0, 6, 6, 6 }, gap = 2, align = "start",
            ui.text(s[2], { size = 15, weight = "semibold", color = ink }),
            ui.text(s[3], { size = 12, color = on and ink or style.on_variant, wrap = true, max_lines = 3,
                            max_width = cell_w - 32 }) },
        }
      end
      return grid_of(cells, cols, gap)
    end,
    ui.section { false,
      choice_row { id = "background", title = "Background", icon = "blur_on",
                   subtitle = function()
                     return get("wallpapers", "background", "blurred") == "wallpaper"
                       and "Only the picker, over your desktop and windows"
                       or "The selected wallpaper, blurred and darkened"
                   end,
                   options = { { "blurred", "Blurred" }, { "wallpaper", "Desktop" } },
                   value = function()
                     return get("wallpapers", "background", "blurred") == "wallpaper" and "wallpaper" or "blurred"
                   end,
                   set = function(v) set("wallpapers", "background", v) end },
    },
    Row { ui.button { "Open the picker", id = "open-picker", icon = "wallpaper", size = "medium",
                      on_click = function() callia.app("picker") end } },
  }
end

-- Wallpaper: how it changes, and who draws it.

local function transition_value() return get("wallpaper", "transition", "random") end
local function transition_length() return tostring(get("wallpaper", "length", "own")) end

-- The preview plays the transition chosen over and over while the page
-- shows, from one of your wallpapers into the one in use.
local plays = state(0)
local playing = transitions.pick(transition_value())
local function play_seconds() return transitions.seconds(playing, transition_length()) end
local next_play
local function play_next()
  if next_play then next_play:stop() end
  if page.value == "wallpaper" then
    playing = transitions.pick(transition_value(), playing)
    plays.value = plays.value + 1
  end
  next_play = callia.after(play_seconds() + 1.3, play_next) -- Then a moment on the new one.
end
next_play = callia.after(0.4, play_next)
callia.on_change(function() return page.value end, function(now) if now == "wallpaper" then play_next() end end)

local function transition_preview(width)
  local n = plays.value
  local new = wallpaper.path and wallpaper.thumbnail(wallpaper.path)
  local others = {}
  for _, w in ipairs(wallpaper.list()) do
    if w.path ~= wallpaper.path then others[#others + 1] = w end
  end
  local before = #others > 0 and wallpaper.thumbnail(others[n % #others + 1].path)
  local ready = new and before and n > 0
  local t = transitions.by_name[playing]
  return Box {
    id = "preview", width = width, height = math.floor(width * 9 / 16), radius = style.round(18), clip = true,
    background = style.container_high,
    ready and Image { new, id = "preview:" .. n, self = "stretch", fit = "cover",
                      previous = before, map = wallpaper.map, transition = playing, enter = { progress = 0 },
                      animate = { progress = ease { duration = play_seconds(), curve = "linear" } } }
      or Icon { "image", size = 32, color = style.on_variant },
    ready and t and Column { self = "stretch", padding = 10, justify = "end", align = "start",
      Row { height = 28, radius = style.round(14), padding = { 0, 12, 0, 10 }, gap = 6, align = "center",
            background = style.container_high,
            Icon { t.icon, size = 16, color = style.on_surface },
            ui.text(t.label .. string.format(" · %.1f s", play_seconds()), { size = 12, weight = "semibold" }) },
    } or nil,
  }
end

-- Subject detection: downloaded, then at work in a process of its own. Asked
-- how far it is twice a second while this page shows.
local detection = state(nil)
local detection_said = ""
local function look()
  local now = wallpaper.detection()
  local said = table.concat({ now.state, now.done, now.total, now.why or "" }, " ")
  if said ~= detection_said then detection_said, detection.value = said, now end
end
look()
callia.every(0.5, function() if page.value == "wallpaper" then look() end end)

-- What a family does without it, or nil.
local function needs_detection(family)
  local now = detection.value.state
  if now ~= "none" and now ~= "error" then return nil end
  return family == "subject" and "They start from the middle until subject detection is downloaded, below"
    or family == "depth" and "They go from the top down until subject detection is downloaded, below" or nil
end

local function megabytes(n) return math.floor(n / 1e6 + 0.5) .. " MB" end

local function detection_row()
  local now = detection.value
  local at = now.state
  local function act(what) return function() wallpaper.detect(what) look() end end
  local busy = at == "downloading" or at == "depths" or at == "working" or at == "waiting"
  local done = now.total > 0 and now.done / now.total or 0
  local said = at == "none" and "Finds what's in front and how near it is, for the Subject and Depth transitions and the Pop-out picker. A "
                                .. megabytes(now.size) .. " download, then it works on this computer"
    or at == "error" and now.why
    or at == "downloading" and "Downloading, " .. megabytes(now.done) .. " of " .. megabytes(now.size)
    or at == "depths" and "Finding what's near and far, " .. now.done .. " of " .. now.total
    or at == "working" and "Cutting out subjects, " .. now.done .. " of " .. now.total
                           .. ". About 10 seconds each, and over 4 GB of memory while it works"
    or at == "waiting" and "Waiting for 5 GB of free memory to cut out subjects, " .. now.done .. " of " .. now.total .. " done"
    or now.subjects and "On. New wallpapers are looked at in the background"
    or "On, for near and far only: cutting out subjects needs more memory than this computer has"
  local buttons = at == "downloading"
      and ui.button { "Stop", id = "detect-stop", kind = "text", size = "small", on_click = act("stop") }
    or (at == "none" or at == "error")
      and ui.button { at == "error" and "Try again" or "Download", id = "detect-install", size = "small", icon = "download",
                      on_click = act("install") }
    or ui.button { "Remove", id = "detect-remove", kind = "text", size = "small", on_click = act("remove") }
  return Column {
    id = "detection", align = "stretch",
    ui.row { title = "Subject detection", leading = "person_search", trailing = buttons },
    Column { padding = { 0, 16, 14, 64 }, gap = 10, align = "stretch",
      ui.text(said, { size = 13, color = at == "error" and style.error or style.on_variant, wrap = true,
                      max_width = page_width() - 80 }),
      busy and ui.progress { id = "detect-progress", width = page_width() - 80, value = done, wavy = at ~= "waiting" } or nil },
  }
end

local families = { { "random", "Any" }, { "subject", "Subject" }, { "depth", "Depth" }, { "simple", "Simple" }, { "sand", "Sand" } }

local function transition_card()
  local value = transition_value()
  local family = transitions.family(value)
  local one = transitions.by_name[value]
  local inner = page_width() - 32
  local said = one and one.what
    or family == "random" and "Any of them, another each time"
    or "Another " .. family .. " one each time"
  if needs_detection(family) then said = said .. ". " .. needs_detection(family) end

  local chips = { gap = 8 }
  for _, f in ipairs(families) do
    chips[#chips + 1] = ui.chip { f[2], id = "family:" .. f[1], selected = family == f[1],
                                  on_click = function() set("wallpaper", "transition", f[1]) end }
  end

  local grid
  if family ~= "random" then
    local options = { { family, "Any of these", "shuffle" } }
    for _, t in ipairs(transitions[family]) do options[#options + 1] = t end
    -- The same columns for every family, so its cards keep their size from one
    -- to another, and full rows reach both edges: the pixels left over go to
    -- the first columns. 8 at most, as many as the subject's family has.
    local cols = math.max(1, math.min(8, (inner + 8) // 120))
    local room = inner - 8 * (cols - 1)
    local cell_w, spare = room // cols, room % cols
    local cells = {}
    for i, o in ipairs(options) do
      local on = o[1] == value
      local background = on and style.secondary_container or style.container_high
      local ink = on and style.on_secondary_container or style.on_surface
      cells[#cells + 1] = Column {
        id = "transition:" .. o[1], width = cell_w + ((i - 1) % cols < spare and 1 or 0), height = 64, radius = style.round(16), padding = { 8, 6 }, gap = 4,
        align = "center", justify = "center", cursor = "pointer", background = background, ring = on and 2.5 or 0,
        hovered = { background = style.hover(background, ink) }, pressed = style.squeeze(16),
        animate = { background = style.soft, ring = style.soft, scale = style.quick, radius = style.quick },
        on_click = function() if not on then set("wallpaper", "transition", o[1]) end end,
        Icon { o[3], size = 20, fill = on and 1 or 0, color = ink },
        ui.text(o[2], { size = 12, weight = "semibold", color = ink, max_width = cell_w - 12, wrap = true, max_lines = 1 }),
      }
    end
    grid = grid_of(cells, cols, 8)
  end

  return ui.card {
    id = "transition", gap = 14, background = style.container,
    Row { justify = "center", transition_preview(math.floor(math.min(inner, 440))) },
    Row(chips),
    ui.text(said:gsub("^%l", string.upper), { size = 13, color = style.on_variant, wrap = true, max_width = inner }),
    grid or false,
  }
end

-- Whether skwd can be asked: nil until it's known.
local has_skwd = callia.keep("has_skwd", nil)
if has_skwd.value == nil then
  exec.run("command -v skwd-helm", function(_, status) has_skwd.value = status == 0 end)
end

-- Plasma's plugin, which make install puts there.
local function has_plugin()
  local data = os.getenv("XDG_DATA_HOME") or ""
  if data == "" then data = home .. "/.local/share" end
  for directory in (data .. ":" .. (os.getenv("XDG_DATA_DIRS") or "/usr/local/share:/usr/share")):gmatch("[^:]+") do
    local file = io.open(directory .. "/plasma/wallpapers/org.callia.wallpaper/metadata.json", "r")
    if file then file:close() return true end
  end
  return false
end

local function wallpaper_page()
  return {
    transition_card,
    ui.section { false, detection_row },
    ui.section { false,
      function()
        local length = transition_length()
        for _, o in ipairs(transitions.lengths) do
          if tonumber(o[1]) and tonumber(o[1]) == tonumber(length) then length = o[1] end
        end
        return wide_row({ id = "length", title = "Length", icon = "timer",
                          subtitle = length == "own" and "Each takes the time it was made for" or "The same for all" },
                        ui.segmented { id = "length:choice", small = true, value = length, options = transitions.lengths,
                                       on_change = function(v) set("wallpaper", "length", v) end }, 360)
      end,
      function()
        local backend = wallpaper.backend
        return wide_row({ id = "backend", title = "Drawn by", icon = "layers",
                          subtitle = backend == "skwd" and "skwd, with its own transitions: the ones above aren't used"
                            or backend == "plasma" and "Plasma, so its icons and selection show over it. It fades: the transitions above aren't used"
                            or "callia, under your windows but over Plasma's icons and selection" },
                        ui.segmented { id = "backend:choice", value = backend,
                                       options = { { "callia", "callia" }, { "plasma", "Plasma" }, { "skwd", "skwd" } },
                                       on_change = function(v)
                                         if v == "skwd" and not has_skwd.value then
                                           say("skwd isn't installed")
                                           return
                                         end
                                         if v == "plasma" and not (os.getenv("XDG_CURRENT_DESKTOP") or ""):find("KDE", 1, true) then
                                           say("That takes KDE Plasma")
                                           return
                                         end
                                         if v == "plasma" and not has_plugin() then
                                           say("Plasma's plugin isn't installed: make install does it")
                                           return
                                         end
                                         set("wallpaper", "backend", v)
                                         if v == "callia" then callia.app("wallpaper") end -- It ended when another took over.
                                       end }, 270)
      end },
    ui.section { "Videos", icon = "smart_display",
      switch_row { id = "pause", title = "Pause under windows", icon = "pause_circle",
                   subtitle = "While a maximized or fullscreen window hides it",
                   on = function() return get("wallpaper", "pause", "covered") ~= "never" end,
                   set = function(on) set("wallpaper", "pause", on and "covered" or "never") end },
      switch_row { id = "pause-battery", title = "Pause on battery", icon = "battery_saver",
                   subtitle = function()
                     return wallpaper.backend == "plasma" and "Not while Plasma draws it" or "A still picture until it's plugged in"
                   end,
                   on = function() return get("wallpaper", "pause_on_battery", false) end,
                   set = function(on) set("wallpaper", "pause_on_battery", tostring(on)) end } },
  }
end

-- Displays: each one's wallpaper, and where the picker opens.

local chosen_display = callia.keep("display", nil) -- Its name; nil for the one this window is on.
local function separate() return wallpaper.separate end

-- What the compositor calls it, without the connector's name that some put there too.
local function display_title(display)
  local said = trim(((display.description or ""):gsub("%s*%(" .. display.name:gsub("%p", "%%%0") .. "%)$", "")))
  return said ~= "" and said or display.name
end

local function the_display(displays)
  local here
  for _, display in ipairs(displays) do
    if display.name == chosen_display.value then return display end
    if display.here then here = display end
  end
  return here or displays[1]
end

local function file_name(path) return path and path:match("[^/]*$") or "None yet" end

-- Them as they stand on the desk, each with its wallpaper.
local function display_map(displays, on)
  local left, top, right, bottom = math.huge, math.huge, -math.huge, -math.huge
  for _, d in ipairs(displays) do
    left, top = math.min(left, d.x), math.min(top, d.y)
    right, bottom = math.max(right, d.x + d.width), math.max(bottom, d.y + d.height)
  end
  local room_w, room_h = page_width() - 32, 220
  local scale = math.min(room_w / (right - left), room_h / (bottom - top))
  local width, height = math.floor((right - left) * scale), math.floor((bottom - top) * scale)
  local map = { width = width, height = height }
  for _, d in ipairs(displays) do
    local chosen = d.name == on.name
    local w, h = math.floor(d.width * scale) - 6, math.floor(d.height * scale) - 6
    local path = wallpaper.on(d.name).path
    local image = path and wallpaper.thumbnail(path)
    map[#map + 1] = Box {
      self = "stretch", align = "start",
      Box {
        id = "display:" .. d.name, width = w, height = h, radius = style.round(12),
        translate_x = math.floor((d.x - left) * scale) + 3, translate_y = math.floor((d.y - top) * scale) + 3,
        background = style.container_high, ring = chosen and #displays > 1 and 2.5 or 0, cursor = "pointer",
        animate = { ring = style.soft },
        on_click = function() chosen_display.value = d.name end,
        Box { self = "stretch", radius = style.round(12), clip = true, justify = "center", align = "center",
              image and Image { image, self = "stretch", fit = "cover" }
                or Icon { "image", size = 24, color = style.on_variant } },
        Column { self = "stretch", padding = 8, justify = "end", align = "start",
          Row { height = 24, radius = style.round(12), padding = { 0, 10 }, align = "center",
                background = style.container_high, ui.text(d.name, { size = 12, weight = "semibold" }) } },
      },
    }
  end
  return Row { justify = "center", Box(map) }
end

local function displays_page()
  return {
    function()
      local displays = callia.displays()
      local on = the_display(displays)
      if not on then return ui.empty { icon = "monitor", title = "No display is known here" } end
      local own = wallpaper.own(on.name)
      local facts = on.name .. ", " .. on.width .. " × " .. on.height
      return Column { gap = 18, align = "stretch",
        ui.card { id = "displays", background = style.container, display_map(displays, on) },
        ui.section { display_title(on), icon = "monitor",
          wide_row({ id = "display-wallpaper", title = file_name(wallpaper.on(on.name).path), icon = "wallpaper",
                     subtitle = facts .. (separate() and (own and ". Its own wallpaper" or ". The shared wallpaper") or "") },
                   Row { gap = 8,
                     own and ui.button { "Use the shared one", id = "display-unset", kind = "text", size = "small",
                                         on_click = function() wallpaper.unset(on.name) end } or false,
                     ui.button { "Choose", id = "display-choose", size = "small", icon = "wallpaper",
                                 on_click = function() callia.app("picker", separate() and on.name or nil) end } },
                   own and 260 or 120) },
      }
    end,
    ui.section { "Wallpapers", icon = "wallpaper",
      function()
        local skwd = wallpaper.backend == "skwd"
        return wide_row({ id = "separate", title = "On each display", icon = "devices",
                          subtitle = skwd and "The same on all: skwd draws it. For one each, choose callia under Wallpaper"
                            or separate() and "Each can have its own; the picker says which it's choosing for"
                            or "All show the same one" },
                        ui.segmented { id = "separate:choice", value = separate() and "separate" or "same",
                                       options = { { "same", "The same" }, { "separate", "Its own" } },
                                       on_change = function(v)
                                         if skwd and v == "separate" then return say("skwd sets every display at once") end
                                         set("wallpaper", "displays", v)
                                         -- Takes over from one that's older than this, which wouldn't know of it.
                                         if wallpaper.backend == "callia" then callia.app("wallpaper") end
                                       end }, 220)
      end },
    function()
      local wanted = get("wallpapers", "display", "focused")
      local rows = { "The picker opens on", icon = "view_carousel" }
      local function choice(value, title, subtitle, icon)
        rows[#rows + 1] = ui.row { id = "opens:" .. value, title = title, subtitle = subtitle, leading = icon,
                                   selected = wanted == value,
                                   on_click = function() set("wallpapers", "display", value) end }
      end
      choice("focused", "The display in use", "Where the compositor puts it: the focused one", "filter_center_focus")
      local there_now = wanted == "focused"
      for _, d in ipairs(callia.displays()) do
        there_now = there_now or d.name == wanted
        choice(d.name, display_title(d), d.name, "monitor")
      end
      if not there_now then choice(wanted, wanted, "Not connected: until it is, the display in use", "monitor") end
      return ui.section(rows)
    end,
  }
end

-- Library: the folders the picker looks in.

local default_folder = "~/Pictures/Wallpapers"
local function folders()
  local list = {}
  for part in get("browser", "directories", default_folder):gmatch("[^,]+") do
    part = trim(part)
    if part ~= "" then list[#list + 1] = part end
  end
  return list
end
local function expand(path) return (path:gsub("^~", function() return home end):gsub("(.)/+$", "%1")) end
local function shorten(path)
  if home ~= "" and (path == home or path:sub(1, #home + 1) == home .. "/") then return "~" .. path:sub(#home + 1) end
  return path
end
local function there(path)
  local file = io.open(path, "r")
  if file then file:close() end
  return file ~= nil
end

local function add_folder(path)
  path = path:gsub("(.)/+$", "%1")
  if path:find(",", 1, true) then return say("A folder with a comma in its name can't be used") end
  local list = folders()
  for _, folder in ipairs(list) do
    if expand(folder) == path then return say(shorten(path) .. " is there already") end
  end
  list[#list + 1] = shorten(path)
  set("browser", "directories", table.concat(list, ", "))
end

local function choose_folder()
  local start = quote(expand(folders()[1] or "~") .. "/")
  exec.run("if command -v kdialog >/dev/null; then kdialog --title 'Add a wallpaper folder' --getexistingdirectory " .. start
           .. "; elif command -v zenity >/dev/null; then zenity --file-selection --directory --title='Add a wallpaper folder' --filename="
           .. start .. "; else exit 127; fi 2>/dev/null", function(output, status)
    if status == 127 then return say("Choosing a folder needs kdialog or zenity") end
    local path = trim(output)
    if status == 0 and path:sub(1, 1) == "/" then add_folder(path) end
  end)
end

local function count_text(n) return n == 1 and "1 wallpaper" or n .. " wallpapers" end

local steam_failing = state(false)
local function library_page()
  return {
    function()
      local list, all = folders(), wallpaper.list()
      local section = { "Folders", icon = "folder" }
      for i, folder in ipairs(list) do
        local path = expand(folder)
        local n = 0
        for _, w in ipairs(all) do if w.path:sub(1, #path + 1) == path .. "/" then n = n + 1 end end
        section[#section + 1] = ui.row {
          id = "folder:" .. folder, title = folder, leading = "folder",
          subtitle = not there(path) and "Not there" or count_text(n),
          trailing = Row { gap = 4,
            ui.icon_button { "folder_open", id = "folder-open:" .. i,
                             on_click = function() exec.run("xdg-open " .. quote(path)) end },
            -- The last one stays: with none, the picker would look in the default.
            #list > 1 and ui.icon_button { "delete", id = "folder-remove:" .. i, on_click = function()
              local kept = {}
              for k, other in ipairs(list) do if k ~= i then kept[#kept + 1] = other end end
              say(folder .. " taken off the list", true)
              set("browser", "directories", table.concat(kept, ", "))
            end } or nil },
        }
      end
      return ui.section(section)
    end,
    Row { ui.button { "Add a folder", id = "folder-add", icon = "create_new_folder", size = "medium",
                      on_click = choose_folder } },
    ui.section { false,
      switch_row { id = "recursive", title = "Include subfolders", icon = "account_tree",
                   subtitle = function() return count_text(#wallpaper.list()) .. " in all" end,
                   on = function() return get("browser", "recursive", true) end,
                   set = function(on) set("browser", "recursive", tostring(on)) end } },
    function()
      return ui.section { "Steam Workshop", icon = "smart_display",
        switch_row { id = "steam", title = "Videos from Steam", icon = "subscriptions",
                     subtitle = "Those it has downloaded for Wallpaper Engine",
                     on = function() return get("browser", "steam", true) end,
                     set = function(on) set("browser", "steam", tostring(on)) end },
        ui.row {
          id = "steam-user", title = "Steam account for steamcmd", leading = "person",
          subtitle = "Only without the Steam app, which downloads them by itself. Log in once with "
            .. "steamcmd +login NAME in a terminal",
          trailing = ui.field {
            id = "steam-user:field", width = 170, value = get("online", "steam_user", ""), placeholder = "None",
            error = steam_failing.value,
            on_submit = function(typed)
              typed = trim(typed)
              steam_failing.value = typed ~= "" and not typed:match("^[%w_.@][%w_.@-]*$")
              if not steam_failing.value then set("online", "steam_user", typed ~= "" and typed or nil) end
            end },
        },
      }
    end,
  }
end

-- Appearance: [style] and the font.

local function time_row(key, title, icon, sun)
  local failing = state(false)
  return function()
    local now = get("style", key, "")
    return ui.row {
      id = key .. "-at", title = title, leading = icon,
      subtitle = now == "" and "At " .. sun:lower() .. "; or type a time, then Enter" or "Empty it for " .. sun:lower(),
      trailing = ui.field {
        id = key .. "-at:field", width = 110, value = now, placeholder = theme[key .. "_at"], error = failing.value,
        on_submit = function(typed)
          typed = trim(typed)
          local h, m = typed:match("^(%d%d?):(%d%d)$")
          local ok = typed == "" or (h and tonumber(h) < 24 and tonumber(m) < 60)
          failing.value = not ok
          if not ok then return end
          if typed ~= "" then typed = string.format("%02d:%s", tonumber(h), m) end
          set("style", key, typed ~= "" and typed or nil)
        end },
    }
  end
end

local function first_font() return trim(theme.sans:match("^[^,:]*") or "") end

local function appearance_page()
  local light_at = time_row("light", "Light from", "wb_twilight", "Sunrise")
  local dark_at = time_row("dark", "Dark from", "bedtime", "Sunset")
  return {
    function()
      local auto = get("style", "mode", "dark") == "auto"
      return ui.section { "Colours", icon = "palette",
        choice_row { id = "mode", title = "Mode", icon = "contrast",
                     subtitle = "The colours themselves come from the wallpaper",
                     options = { { "dark", "Dark" }, { "light", "Light" }, { "auto", "Auto" } },
                     value = function() return get("style", "mode", "dark") end,
                     set = function(v) set("style", "mode", v) end },
        auto and light_at or nil, auto and dark_at or false }
    end,
    ui.section { "Surfaces", icon = "layers",
      slider_row { id = "roundness", title = "Corners", icon = "rounded_corner", low = 0, high = 2, step = 0.05,
                   value = function() return theme.roundness end,
                   set = function(v) set("style", "roundness", format(v)) end,
                   describe = function(v) return v < 0.05 and "Square" or v < 0.75 and "Slightly rounded"
                     or v < 1.25 and "Rounded" or "Extra round" end },
      slider_row { id = "opacity", title = "Opacity", icon = "opacity", low = 0.5, high = 1, bubble = percent,
                   value = function() return theme.opacity end,
                   set = function(v) set("style", "opacity", format(v)) end,
                   describe = function(v) return percent(v) .. ", for panels over the wallpaper" end } },
    ui.section { "Font", icon = "match_case",
      function()
        return ui.row { id = "font", title = first_font(), leading = "match_case",
                        subtitle = "For everything the picker and this window say",
                        on_click = function() font_search.value = "" picking.value = not picking.value end,
                        trailing = Icon { "chevron_right", size = 20, color = style.on_variant } }
      end },
  }
end

-- The font list, in a sheet beside the page: each name with a sample of it.
local function font_choice(name)
  local on = first_font():lower() == name:lower()
  local background = on and style.secondary_container or style.clear
  local ink = on and style.on_secondary_container or style.on_surface
  return Row {
    height = 40, padding = { 0, 14 }, gap = 10, radius = style.round(20), cursor = "pointer", align = "center",
    background = background, hovered = { background = style.hover(on and background or style.container_low, ink) },
    animate = { background = style.soft },
    on_click = function()
      local rest = get("font", "sans", ""):match("^[^,]*,(.*)$") -- The fallbacks after it stay.
      set("font", "sans", rest and name .. "," .. rest or name)
    end,
    ui.text(name, { size = 14, grow = 1, weight = on and "semibold" or nil, color = ink }),
    Text { "Aa", font = name, size = 17, color = on and ink or style.on_variant },
  }
end

local function font_sheet()
  return Column {
    id = "font-sheet", width = not narrow() and sheet_width() or nil, grow = narrow() and 1 or nil, self = "stretch", padding = { 14, 12, 12, 12 }, gap = 10, align = "stretch",
    radius = style.round(22), background = style.container_low,
    Row { padding = { 0, 0, 0, 6 }, align = "center", ui.text("Font", { size = 18, weight = "bold" }), Spacer {},
          ui.icon_button { "close", id = "font-close", on_click = function() picking.value = false end } },
    ui.search { id = "font-search", height = 42, placeholder = "Search fonts", value = font_search.value,
                on_change = function(typed) font_search.value = typed end },
    function()
      local words, list = font_search.value:lower(), {}
      local at
      for _, name in ipairs(fonts.families()) do
        if words == "" or name:lower():find(words, 1, true) then
          list[#list + 1] = name
          if name:lower() == first_font():lower() then at = #list end
        end
      end
      if #list == 0 then return ui.empty { icon = "font_download_off", title = "No font is called that" } end
      return Scroll { id = "fonts:" .. font_search.value, grow = 1, height = 0, fade = style.edge_fade, gap = 2,
                      items = list, row = font_choice, key = function(name) return name end, row_height = 40, start = at }
    end,
  }
end

-- Motion: [animation], and [style] reduced_motion.

local function motion_page()
  return {
    ui.section { false,
      switch_row { id = "animations", title = "Animations", icon = "animation",
                   subtitle = function(on) return on and "Things slide, grow and fade"
                                                    or "Everything jumps straight to its place" end,
                   on = function() return get("animation", "enabled", true) end,
                   set = function(on) set("animation", "enabled", tostring(on)) end },
      choice_row { id = "speed", title = "Speed", icon = "speed", subtitle = "Wallpaper transitions too", width = 320,
                   options = { { "0.5", "Slow" }, { "1", "Normal" }, { "1.5", "Fast" }, { "2", "Faster" } },
                   value = function() return format(get("animation", "speed", 1)) end,
                   set = function(v) set("animation", "speed", v) end },
      choice_row { id = "springs", title = "Springs", icon = "airwave",
                   subtitle = function() return get("animation", "springs", "expressive") == "standard"
                     and "Things settle with barely a bounce" or "A little bounce as things land" end,
                   options = { { "expressive", "Bouncy" }, { "standard", "Calm" } },
                   value = function() return get("animation", "springs", "expressive") end,
                   set = function(v) set("animation", "springs", v) end },
      switch_row { id = "reduced", title = "Reduced motion", icon = "motion_photos_off",
                   subtitle = "No bounce; shapes and panels fade in place",
                   on = function() return get("style", "reduced_motion", false) end,
                   set = function(on) set("style", "reduced_motion", tostring(on)) end } },
  }
end

-- The pages: id, title, icon, what's on it, and the keys Reset takes out.
local pages = {
  { "picker", "Picker", "view_carousel", picker_page, { { "wallpapers", "style" }, { "wallpapers", "background" } } },
  { "wallpaper", "Wallpaper", "wallpaper", wallpaper_page,
    { { "wallpaper", "transition" }, { "wallpaper", "length" }, { "wallpaper", "backend" },
      { "wallpaper", "pause" }, { "wallpaper", "pause_on_battery" } } },
  { "displays", "Displays", "monitor", displays_page, { { "wallpaper", "displays" }, { "wallpapers", "display" } } },
  { "library", "Library", "photo_library", library_page, { { "browser", "directories" }, { "browser", "recursive" },
    { "browser", "steam" },
    { "online", "steam_user" } } },
  { "appearance", "Appearance", "palette", appearance_page,
    { { "style", "mode" }, { "style", "light" }, { "style", "dark" }, { "style", "roundness" }, { "style", "opacity" },
      { "font", "sans" } } },
  { "motion", "Motion", "animation", motion_page,
    { { "animation", "enabled" }, { "animation", "speed" }, { "animation", "springs" }, { "style", "reduced_motion" } } },
}
local built, page_of = {}, {}
for _, p in ipairs(pages) do
  local column = p[4]()
  column.padding, column.gap, column.align = { 6, 24, 24, 24 }, 18, "stretch"
  built[p[1]], page_of[p[1]] = Column(column), p
end

local function go(id)
  if id ~= "appearance" then picking.value = false end
  page.value = id
end

local function reset(p)
  local other = p[1] == "wallpaper" and wallpaper.backend ~= "callia"
  say(p[2] .. " is back to its defaults", true)
  for _, key in ipairs(p[5]) do set(key[1], key[2], nil) end
  if other then callia.app("wallpaper") end
end

local function sidebar()
  if narrow() then
    local items = {}
    for _, p in ipairs(pages) do items[#items + 1] = { p[1], p[3], p[2] } end
    return Box { width = 88, self = "stretch", align = "center", padding = { 4, 0 },
                 ui.rail { id = "rail", items = items, value = page.value, on_change = go } }
  end
  local entries = { width = 208, self = "stretch", padding = { 4, 12 }, gap = 2, align = "stretch" }
  for _, p in ipairs(pages) do
    entries[#entries + 1] = ui.nav { p[3], p[2], id = "nav:" .. p[1], selected = page.value == p[1],
                                     on_click = function() go(p[1]) end }
  end
  return Column(entries)
end

local function body()
  local p = page_of[page.value] or pages[1]
  local changed = false
  local now = conf.parse(text.value)
  for _, key in ipairs(p[5]) do
    if now[key[1]] and now[key[1]][key[2]] ~= nil then changed = true end
  end
  return Column {
    id = "page", grow = 1, self = "stretch", align = "stretch", clip = true, background = style.container_low,
    radius = style.round(22),
    Column {
      id = "page:" .. p[1], grow = 1, align = "stretch",
      enter = { opacity = 0, translate_y = 16 }, exit = { opacity = 0 },
      animate = { opacity = style.fade, translate_y = style.slide },
      Row { padding = { 16, 16, 10, 24 }, gap = 4, align = "center",
            ui.text(p[2], { size = 22, weight = "bold" }), Spacer {},
            changed and ui.button { "Reset", id = "reset", kind = "text", size = "small", icon = "restart_alt",
                                    on_click = function() reset(p) end } or false,
            ui.button { "Config file", id = "config-file", kind = "text", size = "small", icon = "description",
                        on_click = function()
                          local path = quote(conf.path)
                          exec.run("[ -e " .. path .. " ] || : > " .. path .. "; xdg-open " .. path)
                        end } },
      Scroll { id = "scroll:" .. p[1], grow = 1, height = 0, fade = style.edge_fade, built[p[1]] },
    },
  }
end

local shortcuts = {
  ["ctrl+q"] = callia.quit, ["ctrl+w"] = callia.quit,
  ["Escape"] = function() if not picking.value then return false end picking.value = false end,
}
for i, p in ipairs(pages) do shortcuts["ctrl+" .. i] = function() go(p[1]) end end

return Window {
  title = "Picker settings", app_id = "callia-picker.settings",
  size = { 880, 640 }, min_size = { 560, 420 }, decorations = false,
  on_key = ui.keys(shortcuts),
  function()
    return ui.frame {
      ui.title_bar { title = "Picker settings", icon = "tune" },
      Box { grow = 1, height = 0, self = "stretch",
        Row { self = "stretch", align = "stretch", gap = 12, padding = { 0, 12, 12, 0 },
              sidebar,
              -- Narrow, the font list takes the page's place.
              function() return not (picking.value and narrow()) and body() or nil end,
              function() return picking.value and font_sheet() or nil end },
        function()
          return ui.snackbar { id = "undo", text = undo_said.value, action = undo_text.value and "Undo" or nil,
                               on_action = function()
                                 local before = undo_text.value
                                 undo_close()
                                 conf.restore(conf.path, before)
                               end,
                               on_close = undo_close }
        end },
    }
  end,
}
