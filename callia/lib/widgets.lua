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
--                       card, track; busy, how busy the wallpaper is there;
--                       clash, whether its ink would sink into it there)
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
    local busy = c.busy > 0.3 or c.clash
    local pad_y, pad_x = busy and 12 or 0, busy and 20 or 8
    -- The digits' widths in em (condensed), the colon narrower, seconds small.
    local units = 4 * 0.54 + 0.3 + (o.seconds and 0.06 + 2 * 0.54 * 0.42 or 0)
    local pill = date and math.max(14, math.floor(math.min(t.height, t.width / 3) * 0.12)) or 0
    local below = date and pill * 1.5 + 12 + 6 or 0
    local size = math.floor(math.min((t.height - 2 * pad_y - below) / 1.32, (t.width - 2 * pad_x) / units))
    local function digits(text, id, color, scale)
      return ui.roll { text, id = t.id .. ":" .. id, size = math.floor(size * (scale or 1)), weight = DIGITS.weight,
                       stretch = DIGITS.stretch, round = DIGITS.round, color = color }
    end
    local time = Row {
      gap = 0, align = "end",
      digits(clock.format(o.hours == "12" and "%-I" or "%H"), "h", c.accent),
      Text { ":", font = style.font, size = size, weight = DIGITS.weight, stretch = DIGITS.stretch, color = c.muted, opacity = 0.7 },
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
    Text { os.date("%B"), font = style.font, size = 22, weight = DIGITS.weight, stretch = 75, round = 100, color = c.accent, grow = 1 },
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
        (day >= 1 and day <= days) and Text { tostring(day), font = style.font,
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
        Text { clock.format("%-d"), font = style.font, size = math.floor(side * 0.5), weight = DIGITS.weight, stretch = 70, round = 100,
               color = c.on_container, translate_y = -math.floor(side * 0.05) },
      },
    }
  end,
})

-- Analog: a clock face in a cookie, the hands as pills.

-- A hand: a pill from the middle out to length, turned by degrees. It is
-- the top half of a box twice as long, so it turns about the middle.
local function hand(length, width, color, degrees, id)
  return Box {
    id = id, width = width, height = 2 * length, rotation = degrees,
    Column { width = width, height = 2 * length,
             Box { width = width, height = length + width / 2, radius = style.round(width / 2), background = color } },
  }
end

kind("analog", {
  title = "Analog clock", icon = "nest_clock_farsight_analog", sizes = { "2x2", "1x1" }, frame = false,
  options = {
    { key = "seconds", title = "Seconds", kind = "switch", default = false },
  },
  bleed = true,
  build = function(t)
    local c = t.c
    local h, m = tonumber(clock.format("%H")), tonumber(clock.format("%M"))
    local sec = t.options.seconds and tonumber(clock.format("%S")) or nil
    local side = math.floor(math.min(t.width, t.height))
    local r = side / 2
    local ticks = {}
    for i = 0, 11 do
      local a = math.rad(i * 30)
      local d = r * 0.78
      local big = i % 3 == 0
      local dot = big and math.max(6, side * 0.045) or math.max(3, side * 0.025)
      ticks[#ticks + 1] = Box { width = dot, height = dot, radius = style.round(dot / 2),
                                background = big and c.on_container or callia.alpha(c.on_container, 0.45),
                                translate_x = math.floor(d * math.sin(a)), translate_y = math.floor(-d * math.cos(a)) }
    end
    local face = { width = side, height = side, shape = "cookie12", background = c.container,
                   justify = "center", align = "center" }
    for _, tick in ipairs(ticks) do face[#face + 1] = tick end
    face[#face + 1] = hand(r * 0.42, math.max(8, side * 0.07), c.accent, (h % 12 + m / 60) * 30, t.id .. ":h")
    face[#face + 1] = hand(r * 0.62, math.max(6, side * 0.045), c.on_container, m * 6, t.id .. ":m")
    if sec then face[#face + 1] = hand(r * 0.68, 2, c.ink, sec * 6, t.id .. ":s") end
    local dot = math.max(10, side * 0.08)
    face[#face + 1] = Box { width = dot, height = dot, radius = style.round(dot / 2), background = c.accent }
    return Box { self = "stretch", grow = 1, justify = "center", align = "center", Box(face) }
  end,
})

-- Battery: the charge in a ring, or a ring beside what it's doing.

kind("battery", {
  title = "Battery", icon = "battery_horiz_075", sizes = { "1x1", "2x1" },
  options = {},
  build = function(t)
    local c = t.c
    if not battery.present then
      return Column { self = "stretch", grow = 1, justify = "center", align = "center", gap = 4,
                      Icon { "battery_unknown", size = 28, color = c.muted },
                      ui.text("No battery", { size = 12, color = c.muted }) }
    end
    local percent = battery.percent or 0
    local low = percent <= 15 and not battery.charging
    local size = math.floor(math.min(t.height, t.w >= 2 and t.width / 2.4 or t.width) * 0.86)
    local ring = Box { width = size, height = size, justify = "center", align = "center",
      ui.progress { value = percent / 100, ring = true, size = size, thickness = math.max(6, math.floor(size / 9)),
                    color = low and style.danger or c.accent, track = c.track, wavy = battery.charging },
      Column { align = "center", gap = 0,
        Icon { battery.charging and "bolt" or battery.plugged and "power" or "battery_full", size = math.floor(size * 0.2),
               fill = 1, color = c.accent },
        ui.roll { tostring(math.floor(percent + 0.5)), id = t.id .. ":p", size = math.floor(size * 0.3),
                  weight = DIGITS.weight, stretch = 70, round = 100, color = c.ink } } }
    if t.w < 2 then return Box { self = "stretch", grow = 1, justify = "center", align = "center", ring } end
    local left = battery.seconds and battery.seconds > 0
      and string.format("%d h %02d min", battery.seconds // 3600, battery.seconds % 3600 // 60) or nil
    return Row { self = "stretch", grow = 1, gap = 14, align = "center", padding = { 0, 4 },
      ring,
      Column { grow = 1, gap = 4, align = "start",
        Box { radius = style.round(999), background = c.container, padding = { 3, 10 },
              ui.text(battery.charging and "Charging" or battery.plugged and "Plugged in" or "On battery",
                      { size = 12, weight = "bold", color = c.on_container }) },
        left and ui.text(battery.charging and left .. " to full" or left .. " left",
                         { size = 12, weight = "medium", color = c.muted }) or false } }
  end,
})

-- Note: a few words kept on the desktop.

kind("note", {
  title = "Note", icon = "sticky_note_2", sizes = { "2x2", "2x1", "4x2" },
  options = {
    { key = "text", title = "Text", kind = "field", default = "Write something in the editor" },
  },
  bleed = true,
  build = function(t)
    local c = t.c
    local size = t.h >= 2 and (t.w >= 4 and 26 or 20) or 16
    return Column {
      self = "stretch", grow = 1, padding = 18, gap = 8, background = c.container, align = "start",
      Icon { "format_quote", size = 26, fill = 1, color = c.accent },
      Text { t.options.text, font = style.font, size = size, weight = 650, color = c.on_container, wrap = true,
             max_width = t.width - 36, max_lines = math.max(1, math.floor((t.height - 70) / (size * 1.3))) },
    }
  end,
})

-- Countdown: the days until a date, a new year's by default.

local function days_until(text)
  local now = os.date("*t")
  local y, mo, d = (text or ""):match("^(%d%d%d%d)%-(%d%d?)%-(%d%d?)$")
  local target
  if y then
    target = os.time { year = tonumber(y), month = tonumber(mo), day = tonumber(d), hour = 12 }
  else
    mo, d = (text or ""):match("^(%d%d?)%-(%d%d?)$")
    mo, d = tonumber(mo) or 1, tonumber(d) or 1
    target = os.time { year = now.year, month = mo, day = d, hour = 12 }
    if target < os.time { year = now.year, month = now.month, day = now.day, hour = 12 } then
      target = os.time { year = now.year + 1, month = mo, day = d, hour = 12 }
    end
  end
  local today = os.time { year = now.year, month = now.month, day = now.day, hour = 12 }
  return math.floor((target - today) / 86400 + 0.5)
end

kind("countdown", {
  title = "Days until", icon = "event_upcoming", sizes = { "1x1", "2x1" },
  options = {
    { key = "title", title = "What", kind = "field", default = "New year" },
    { key = "date", title = "When (MM-DD or YYYY-MM-DD)", kind = "field", default = "01-01" },
  },
  bleed = true,
  build = function(t)
    clock.format("%d") -- Again as the day turns.
    local c = t.c
    local days = days_until(t.options.date)
    local word = days == 0 and "Today" or days < 0 and "days ago" or days == 1 and "day" or "days"
    local side = math.min(t.width, t.height)
    local number = Text { font = style.font, days == 0 and "!" or tostring(math.abs(days)), size = math.floor(side * 0.42),
                          weight = DIGITS.weight, stretch = 70, round = 100, color = c.on_container }
    local label = Column { gap = 0, align = t.w >= 2 and "start" or "center",
      ui.text(word, { size = math.max(11, math.floor(side * 0.12)), weight = "bold", color = c.on_container }),
      ui.text(t.options.title, { size = math.max(11, math.floor(side * 0.11)), color = c.on_container,
                                 wrap = true, max_lines = 1, max_width = t.w >= 2 and t.width * 0.5 or t.width - 16 }) }
    return Box { self = "stretch", grow = 1, background = c.container, justify = "center", align = "center",
      t.w >= 2 and Row { gap = 12, align = "center", number, label }
               or Column { gap = 0, align = "center", number, label } }
  end,
})

-- Storage: how full the root and home filesystems are, read every minute
-- while one is on the desktop.

local disks = state({})
local disk_timer
local function read_disks()
  exec.run("df -B1 --output=target,size,used / \"$HOME\" 2>/dev/null", function(output)
    local found, seen = {}, {}
    for target, size, used in output:gmatch("\n(%S+)%s+(%d+)%s+(%d+)") do
      if not seen[target] then
        seen[target] = true
        found[#found + 1] = { target = target, size = tonumber(size), used = tonumber(used) }
      end
    end
    disks.value = found
  end)
end

local function gb(bytes) return bytes >= 1e12 and string.format("%.1f TB", bytes / 1e12) or string.format("%.0f GB", bytes / 1e9) end

kind("storage", {
  title = "Storage", icon = "hard_drive", sizes = { "2x1", "2x2" },
  options = {},
  uses = function(on)
    if on and not disk_timer then
      read_disks()
      disk_timer = callia.every(60, read_disks)
    elseif not on and disk_timer then
      disk_timer:stop()
      disk_timer = nil
    end
  end,
  build = function(t)
    local c = t.c
    local rows = { self = "stretch", grow = 1, gap = 10, justify = "center", align = "stretch" }
    for i, d in ipairs(disks.value) do
      if i > (t.h >= 2 and 3 or 1) then break end
      local f = d.size > 0 and d.used / d.size or 0
      rows[#rows + 1] = Column { gap = 4, align = "stretch",
        Row { gap = 8, align = "center",
          Icon { d.target == "/" and "hard_drive" or "home", size = 18, color = c.accent },
          ui.text(d.target == "/" and "System" or "Home", { size = 13, weight = "bold", color = c.ink, grow = 1 }),
          ui.roll { tostring(math.floor(f * 100 + 0.5)) .. "%", id = t.id .. ":" .. d.target, size = 20,
                    weight = DIGITS.weight, stretch = 70, round = 100, color = c.ink } },
        ui.progress { value = f, width = t.width, thickness = 6, color = c.accent, track = c.track },
        ui.text(gb(d.size - d.used) .. " free of " .. gb(d.size), { size = 11, color = c.muted }) }
    end
    if #rows == 0 then rows[1] = ui.text("Reading…", { size = 12, color = c.muted }) end
    return Column(rows)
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
