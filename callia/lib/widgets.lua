-- The desktop's widgets (1.7): local widgets = require "widgets".
--
-- Each kind is a table in widgets.kinds:
--   title, icon         how the editor's list shows it
--   sizes               the size classes it comes in, as "WxH" in grid cells
--                       ("1x1", "2x1", "2x2", "4x2"), the first its default
--   options             { { key, title, kind = "switch"|"choice"|"field",
--                         default, choices = { { value, "Label" } } } }
--   build(t)            its content, in a build: t.w and t.h its cells,
--                       t.width and t.height its inside in pixels, t.options
--                       (every option's value, as default's type), t.id,
--                       t.c its colours, from the wallpaper under it (ink,
--                       muted, accent, on_accent, container, on_container,
--                       card, track; busy, how busy the wallpaper is there)
--   frame               false: drawn straight on the wallpaper, no card
--   uses(on)            called by the desktop as the first one is placed and
--                       the last one goes (what it samples or polls)
--   prepare(options)    called (outside a build) for each placed one when the
--                       layout changes: work its build will need, started
--
-- shell/desktop.lua places them on its grid, and its edit mode adds, moves,
-- resizes and sets them.

local ui = require "ui"
local player = require "player"

local widgets = { kinds = {}, order = {} }

local function kind(name, t)
  widgets.kinds[name] = t
  widgets.order[#widgets.order + 1] = name
end

-- The value of an option as its default's type.
function widgets.value(def, raw)
  if raw == nil then return def.default end
  if type(def.default) == "boolean" then return raw == true or raw == "true" end
  if type(def.default) == "number" then return tonumber(raw) or def.default end
  return raw
end

local function home(path)
  if path:sub(1, 1) == "~" then return (os.getenv("HOME") or "") .. path:sub(2) end
  return path
end

-- Clock: condensed heavy digits, the hours in the accent, the date in a
-- filled pill. On a busy part of the wallpaper it sits on a soft card.

local DIGITS = { weight = 800, stretch = 62, round = 100 }

kind("clock", {
  title = "Clock", icon = "schedule", sizes = { "2x1", "2x2", "4x2" }, frame = false,
  options = {
    { key = "seconds", title = "Seconds", kind = "switch", default = false },
    { key = "hours", title = "Hours", kind = "choice", default = "24", choices = { { "24", "24-hour" }, { "12", "12-hour" } } },
    { key = "date", title = "The date under it", kind = "switch", default = true },
  },
  build = function(t)
    local o, c = t.options, t.c
    local date = o.date and t.h >= 2
    local busy = c.busy > 0.3
    local pad_y, pad_x = busy and 12 or 0, busy and 20 or 8
    -- The digits' widths in em (condensed), the colon narrower, seconds small.
    local units = 4 * 0.54 + 0.3 + (o.seconds and 0.06 + 2 * 0.54 * 0.42 or 0)
    local pill = date and math.max(14, math.floor(math.min(t.height, t.width / 3) * 0.12)) or 0
    local below = date and pill * 1.4 + 12 + 6 or 0
    local size = math.floor(math.min((t.height - 2 * pad_y - below) / 1.24, (t.width - 2 * pad_x) / units))
    local function digits(text, id, color, scale)
      return ui.roll { text, id = t.id .. ":" .. id, size = math.floor(size * (scale or 1)), weight = DIGITS.weight,
                       stretch = DIGITS.stretch, round = DIGITS.round, color = color }
    end
    local time = Row {
      gap = 0, align = "end",
      digits(clock.format(o.hours == "12" and "%-I" or "%H"), "h", c.accent),
      Text { ":", size = size, weight = DIGITS.weight, stretch = DIGITS.stretch, color = c.muted, opacity = 0.7 },
      digits(clock.format("%M"), "m", c.ink),
      o.seconds and Box { padding = { 0, 0, math.floor(size * 0.12), math.floor(size * 0.06) },
                          digits(clock.format("%S"), "s", c.muted, 0.42) } or false,
    }
    return Column {
      self = "stretch", grow = 1, justify = "center", align = "center", gap = 6,
      padding = { pad_y, pad_x }, radius = style.round(28),
      background = busy and callia.alpha(c.card, 0.6) or nil, animate = { background = style.soft },
      time,
      date and Box {
        radius = style.round(999), background = c.container, padding = { 6, 16 },
        animate = { background = style.soft },
        ui.text(clock.format("%A, %-d %B"), { size = pill, weight = "bold",
                                              color = c.on_container }),
      } or false,
    }
  end,
})

-- Date: the day in a cookie, or the month with today filled in.

local function month(t)
  local c = t.c
  local now = os.date("*t")
  local first = os.time { year = now.year, month = now.month, day = 1, hour = 12 }
  local offset = (tonumber(os.date("%u", first)) - 1) -- Monday first.
  local days = tonumber(os.date("%d", os.time { year = now.year, month = now.month + 1, day = 0, hour = 12 }))
  local cell = math.floor(math.min(t.width / 7, (t.height - 34) / 7))
  local rows = { Row { gap = 8, align = "center", padding = { 0, 0, 4, 0 },
    Text { os.date("%B"), size = 22, weight = DIGITS.weight, stretch = 75, round = 100, color = c.accent, grow = 1 },
    Box { radius = style.round(999), background = c.container, padding = { 2, 10 },
          ui.text(tostring(now.year), { size = 12, weight = "bold", color = c.on_container }) } } }
  local header = { gap = 0 }
  for i, d in ipairs { "M", "T", "W", "T", "F", "S", "S" } do
    header[#header + 1] = Box { width = cell, height = cell, justify = "center", align = "center",
                                ui.text(d, { size = 11, weight = "bold", color = i >= 6 and c.accent or c.muted }) }
  end
  rows[#rows + 1] = Row(header)
  local day = 1 - offset
  while day <= days do
    local row = { gap = 0 }
    for _ = 1, 7 do
      local today = day == now.day
      row[#row + 1] = Box {
        width = cell, height = cell, justify = "center", align = "center",
        shape = today and "cookie9" or nil, radius = style.round(cell / 2),
        background = today and c.accent or style.clear,
        (day >= 1 and day <= days) and Text { tostring(day),
          size = math.max(11, math.floor(cell * (today and 0.46 or 0.4))), weight = today and 800 or 500,
          stretch = today and 80 or nil, color = today and c.on_accent or c.ink } or false,
      }
      day = day + 1
    end
    rows[#rows + 1] = Row(row)
  end
  rows.gap, rows.align, rows.self, rows.justify = 0, "stretch", "center", "center"
  return Column(rows)
end

kind("date", {
  title = "Date", icon = "calendar_today", sizes = { "1x1", "2x2" },
  options = {},
  bleed = true,
  build = function(t)
    clock.format("%d") -- Builds again as the day turns.
    local c = t.c
    if t.w >= 2 and t.h >= 2 then return Box { self = "stretch", grow = 1, padding = 14, month(t) } end
    local side = math.min(t.width, t.height)
    return Box {
      self = "stretch", grow = 1, justify = "center", align = "center", background = c.container,
      Column {
        justify = "center", align = "center", gap = 0,
        ui.text(clock.format("%a"):upper(), { size = math.floor(side * 0.14), weight = "bold", color = c.on_container }),
        Text { clock.format("%-d"), size = math.floor(side * 0.5), weight = DIGITS.weight, stretch = 70, round = 100,
               color = c.on_container, translate_y = -math.floor(side * 0.05) },
      },
    }
  end,
})

-- Media: the player's card, or its compact form.

kind("media", {
  title = "Now playing", icon = "music_note", sizes = { "4x2", "2x1" },
  options = {},
  uses = function(on) player.showing("desktop", on) end,
  -- The player's card is the widget's card: to its edges, no frame around it.
  bleed = true,
  build = function(t)
    if not media.present or not media.title then
      return Row { self = "stretch", grow = 1, gap = 10, justify = "center", align = "center",
                   Icon { "music_off", size = 22, color = t.c.muted },
                   ui.text("Nothing playing", { size = 14, color = t.c.muted }) }
    end
    if t.h >= 2 then
      return player.card { id = t.id .. ":card", width = t.width, height = t.height, padding = 16, radius = 26 }
    end
    return Box { self = "stretch", grow = 1, justify = "center", align = "center",
                 player.compact { id = t.id .. ":compact", height = math.min(48, t.height), width = t.width } }
  end,
})

-- System: the processor and the memory, read from /proc every two seconds
-- while one is on the desktop.

local stats = state({ cpu = 0, memory = 0, used = 0, total = 0 })
local timer, last_busy, last_total
local function sample()
  local f = io.open("/proc/stat")
  local line = f and f:read("*l")
  if f then f:close() end
  local cpu = stats.value.cpu
  if line then
    local n = {}
    for v in line:gmatch("%d+") do n[#n + 1] = tonumber(v) end
    local idle = (n[4] or 0) + (n[5] or 0)
    local total = 0
    for i = 1, math.min(#n, 8) do total = total + n[i] end
    if last_total and total > last_total then
      cpu = 1 - (idle - last_busy) / (total - last_total)
    end
    last_busy, last_total = idle, total
  end
  local mem = {}
  f = io.open("/proc/meminfo")
  if f then
    for l in f:lines() do
      local key, value = l:match("^(%w+):%s+(%d+)")
      if key then mem[key] = tonumber(value) end
    end
    f:close()
  end
  local total, available = mem.MemTotal or 0, mem.MemAvailable or 0
  stats.value = { cpu = math.max(0, math.min(1, cpu)), memory = total > 0 and (total - available) / total or 0,
                  used = (total - available) / 1048576, total = total / 1048576 }
end

local function ring(label, fraction, detail, size, c)
  return Column { gap = 6, align = "center", grow = 1,
    Box { width = size, height = size, justify = "center", align = "center",
      ui.progress { value = fraction, ring = true, size = size, thickness = math.max(6, math.floor(size / 9)),
                    color = c.accent, track = c.track },
      ui.roll { tostring(math.floor(fraction * 100 + 0.5)), id = "sys:" .. label, size = math.floor(size * 0.34),
                weight = DIGITS.weight, stretch = 70, round = 100, color = c.ink } },
    Box { radius = style.round(999), background = c.container, padding = { 3, 10 },
          ui.text(label, { size = 12, weight = "bold", color = c.on_container }) },
    detail and ui.text(detail, { size = 11, weight = "medium", color = c.muted }) or false,
  }
end

kind("system", {
  title = "System", icon = "monitoring", sizes = { "2x1", "2x2" },
  options = {},
  uses = function(on)
    if on and not timer then
      sample()
      timer = callia.every(2, sample)
    elseif not on and timer then
      timer:stop()
      timer = nil
    end
  end,
  build = function(t)
    local s = stats.value
    local size = math.floor(math.min(t.height * (t.h >= 2 and 0.58 or 0.56), t.width / 2.6))
    return Row { self = "stretch", grow = 1, gap = 8, align = "center", justify = "center",
      ring("CPU", s.cpu, nil, size, t.c),
      ring("Memory", s.memory, t.h >= 2 and string.format("%.1f of %.0f GB", s.used, s.total) or nil, size, t.c),
    }
  end,
})

-- Photo: a picture from a folder, a new one every so often.

local listing = state({})  -- Folder: its pictures.
local listed = {}
local turn = state(0)
callia.every(60, function() turn.value = turn.value + 1 end)
local function list(folder)
  if listed[folder] then return end
  listed[folder] = true
  local quoted = "'" .. home(folder):gsub("'", "'\\''") .. "'"
  exec.run("find -L " .. quoted .. " -maxdepth 4 -type f \\( -iname '*.jpg' -o -iname '*.jpeg' -o -iname '*.png' "
           .. "-o -iname '*.webp' \\) 2>/dev/null | sort", function(output)
    local found = {}
    for line in output:gmatch("[^\n]+") do found[#found + 1] = line end
    local now = {}
    for k, v in pairs(listing.value) do now[k] = v end
    now[folder] = found
    listing.value = now
    callia.after(3600, function() listed[folder] = nil end) -- Looked at again within the hour.
  end)
end

kind("photo", {
  title = "Photo", icon = "image", sizes = { "2x2", "1x1", "2x1", "4x2" },
  options = {
    { key = "folder", title = "Folder", kind = "field", default = "~/Pictures" },
    { key = "minutes", title = "A new one every", kind = "choice", default = "15",
      choices = { { "5", "5 min" }, { "15", "15 min" }, { "60", "Hour" } } },
  },
  -- Inside the card, to its edges.
  bleed = true,
  prepare = function(options) list(options.folder) end,
  build = function(t)
    local folder = t.options.folder
    local found = listing.value[folder]
    if not found or #found == 0 then
      return Column { self = "stretch", grow = 1, gap = 6, justify = "center", align = "center",
                      Icon { "image", size = 28, color = t.c.muted },
                      ui.text(found and "No pictures in " .. folder or "Looking in " .. folder,
                              { size = 12, color = t.c.muted, wrap = true, max_width = t.width - 16 }) }
    end
    local every = math.max(1, tonumber(t.options.minutes) or 15)
    local index = math.floor(turn.value / every) % #found + 1
    local path = found[index]
    return Box { self = "stretch", grow = 1, clip = true,
                 Image { path, id = t.id .. ":" .. path, width = t.width, height = t.height, fit = "cover",
                         enter = { opacity = 0 }, exit = { opacity = 0 }, animate = { opacity = style.soft } } }
  end,
})

return widgets
