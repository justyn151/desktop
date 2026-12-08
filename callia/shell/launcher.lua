-- The launcher: Super+D (`callia msg launcher toggle`). One search, no
-- prefixes: what's typed is looked for everywhere at once, and each kind
-- shows in its own section.
--
--   an answer   maths (2^10, sqrt(2)*3, 15% of 80), units (10 km to mi,
--               72 f in c, 3 gib to mb) and currencies (25 usd to eur,
--               rates fetched once a day); Enter copies it
--   Apps        the desktop's applications
--   Settings    Settings' pages, by what's on them (glass, bar, wallpaper…)
--   Files       in your home folder, from three letters typed
--   Commands    the commands on PATH; Shift+Enter runs what's typed as is
--
--   Up, Down, Ctrl+P, Ctrl+N, Ctrl+J   move through all of them
--   Tab                                put the selected name in the search
--   Ctrl+U                             clear the search
--   Escape, or a click outside         close
--
-- `callia msg launcher show TEXT` opens it with TEXT typed (a calculator key).

local ui = require "ui"
local conf = require "conf"

local width = 640
local row_height = 52
local max_height = 470

-- Under livia in floating mode the bar is a taskbar along the bottom, and
-- the launcher opens from its start button: bottom left, just above it.
local above_taskbar = conf.get("bar", "taskbar_height", 44) + 2 * 6 + 4
local function from_start() return compositor.mode() == "floating" end
-- How it opens and closes: the modal kind (ui.motion), rising from the start
-- button in floating mode, dropping from the top otherwise.
local modal = ui.motion("modal", { rise = function() return from_start() and 16 or -16 end })

local icons = {
  search = "search", close = "close", console = "terminal", enter = "keyboard_return", calc = "calculate",
  convert = "swap_horiz", money = "currency_exchange", file = "description", folder = "folder",
  copy = "content_copy",
}

local open = state(false)
callia.on_change(function() return open.value end, function(on) if on then ui.only("launcher") end end) -- One open at a time.
local query = state("")
local selected = state(1)
local message = state(nil) -- Why the last action failed.
local found_files = state({ query = "", list = {} })
local rates = state(nil)   -- { day = "2026-12-07", [code] = per euro }

local function close() open.value = false end

local function show()
  apps.refresh()
  query.value, selected.value, message.value = "", 1, nil
  open.value = true
end

local look_for_files, rates_for -- Further down, with the files and the currencies.

-- `callia msg launcher show "10 usd to eur"` opens it with that typed.
callia.on_message(function(what, text)
  if what == "toggle" then
    if open.value then close() else show() end
  elseif what == "show" then
    show()
    if text then query.value = text look_for_files(text) rates_for(text) end
  elseif what == "hide" then
    close()
  end
end)

local function quote(text) return "'" .. tostring(text):gsub("'", "'\\''") .. "'" end

-- A number for reading: no trailing zeros, thousands apart by a thin space.
local function trim(n)
  if n ~= n or n == math.huge or n == -math.huge then return nil end
  if math.abs(n) >= 1e15 or (n ~= 0 and math.abs(n) < 1e-6) then return string.format("%.6g", n) end
  local text = string.format("%.10f", n):gsub("0+$", ""):gsub("%.$", "")
  local sign, int, frac = text:match("^(-?)(%d+)(.*)$")
  local groups = {}
  for i = #int, 1, -3 do table.insert(groups, 1, int:sub(math.max(1, i - 2), i)) end
  return sign .. table.concat(groups, "\u{2009}") .. frac
end

-- Maths: digits, operators, brackets and a few functions, nothing else.

local maths = {
  sqrt = math.sqrt, abs = math.abs, floor = math.floor, ceil = math.ceil,
  round = function(x) return math.floor(x + 0.5) end,
  sin = math.sin, cos = math.cos, tan = math.tan, asin = math.asin, acos = math.acos, atan = math.atan,
  ln = math.log, log = function(x, b) return math.log(x, b or 10) end, exp = math.exp,
  min = math.min, max = math.max, pi = math.pi, e = math.exp(1),
}

local function calculate(text)
  local expr = text:lower():gsub("×", "*"):gsub("÷", "/"):gsub("(%d),(%d%d%d)", "%1%2")
  -- 15% of 80, 20% off 50
  local p, of, n = expr:match("^%s*([%d%.]+)%s*%%%s*(of+)%s*([%d%.]+)%s*$")
  if p and tonumber(p) and tonumber(n) then
    local v = tonumber(p) / 100 * tonumber(n)
    if of == "off" then v = tonumber(n) - v end
    return v
  end
  if not expr:find("[%+%-%*/%^%%%(]") and not expr:find("%a") then return nil end -- A plain number isn't maths.
  if expr:find("[^%d%s%+%-%*/%^%%%.%(%),%a]") then return nil end
  for word in expr:gmatch("%a+") do
    if not maths[word] then return nil end
  end
  local chunk = load("return " .. expr, "=maths", "t", maths)
  if not chunk then return nil end
  local ok, value = pcall(chunk)
  if not ok or type(value) ~= "number" then return nil end
  return value
end

-- Units

local units = {} -- name -> { dimension, factor to the dimension's base }
local function unit(dimension, factor, ...)
  for _, name in ipairs { ... } do units[name] = { dimension, factor } end
end
unit("length", 1, "m", "meter", "meters", "metre", "metres")
unit("length", 1000, "km", "kilometer", "kilometers", "kilometre", "kilometres")
unit("length", 0.01, "cm", "centimeter", "centimeters")
unit("length", 0.001, "mm", "millimeter", "millimeters")
unit("length", 1609.344, "mi", "mile", "miles")
unit("length", 0.9144, "yd", "yard", "yards")
unit("length", 0.3048, "ft", "foot", "feet")
unit("length", 0.0254, "in", "inch", "inches")
unit("mass", 1, "kg", "kilogram", "kilograms", "kilo", "kilos")
unit("mass", 0.001, "g", "gram", "grams")
unit("mass", 1e-6, "mg", "milligram", "milligrams")
unit("mass", 1000, "t", "tonne", "tonnes")
unit("mass", 0.45359237, "lb", "lbs", "pound", "pounds")
unit("mass", 0.028349523125, "oz", "ounce", "ounces")
unit("data", 1, "b", "byte", "bytes")
unit("data", 1e3, "kb") unit("data", 1e6, "mb") unit("data", 1e9, "gb") unit("data", 1e12, "tb")
unit("data", 1024, "kib") unit("data", 1024 ^ 2, "mib") unit("data", 1024 ^ 3, "gib") unit("data", 1024 ^ 4, "tib")
unit("time", 1, "s", "sec", "second", "seconds")
unit("time", 0.001, "ms", "millisecond", "milliseconds")
unit("time", 60, "min", "minute", "minutes")
unit("time", 3600, "h", "hr", "hour", "hours")
unit("time", 86400, "d", "day", "days")
unit("time", 604800, "wk", "week", "weeks")
unit("volume", 1, "l", "liter", "liters", "litre", "litres")
unit("volume", 0.001, "ml", "milliliter", "milliliters")
unit("volume", 3.785411784, "gal", "gallon", "gallons")
unit("volume", 0.0295735295625, "floz")
unit("speed", 1, "m/s", "mps")
unit("speed", 1 / 3.6, "km/h", "kmh", "kph")
unit("speed", 0.44704, "mph")
unit("temperature", 0, "c", "°c", "celsius")
unit("temperature", 0, "f", "°f", "fahrenheit")
unit("temperature", 0, "k", "kelvin")

local function to_celsius(v, u)
  if u:find("f") then return (v - 32) * 5 / 9 elseif u:find("^k") then return v - 273.15 end
  return v
end
local function from_celsius(v, u)
  if u:find("f") then return v * 9 / 5 + 32 elseif u:find("^k") then return v + 273.15 end
  return v
end

-- "10 km to mi", "10km in mi", "10 km as mi": the number and the two names.
local function split_conversion(text)
  local t = text:lower()
  for _, word in ipairs { "to", "in", "as" } do
    local n, from, to = t:match("^%s*(%-?[%d%.]+)%s*([%a/°]+)%s+" .. word .. "%s+([%a/°]+)%s*$")
    if n and tonumber(n) then return tonumber(n), from, to end
  end
end

local function convert(text)
  local n, from, to = split_conversion(text)
  if not n then return nil end
  local a, b = units[from], units[to]
  if not a or not b or a[1] ~= b[1] then return nil end
  if a[1] == "temperature" then return from_celsius(to_celsius(n, from), to), to end
  return n * a[2] / b[2], to
end

-- Currencies: the European Central Bank's rates (frankfurter.dev, no key),
-- fetched once a day, and only once a conversion between currencies is typed.

local currencies = {}
for code in ("usd eur gbp jpy cny idr sgd myr aud cad chf hkd krw inr thb php nzd sek nok dkk pln czk huf "
             .. "try zar brl mxn ils ron bgn isk"):gmatch("%a+") do
  currencies[code] = true
end
local fetching = false

local function fetch_rates()
  local day = os.date("%Y-%m-%d")
  if fetching or (rates.value and rates.value.day == day) then return end
  if rates.value and rates.value.failed then rates.value = nil end
  fetching = true
  exec.run("curl -sfL --max-time 6 https://api.frankfurter.dev/v1/latest", function(output, status)
    fetching = false
    local got, count = { day = day, eur = 1 }, 0
    for code, rate in (output or ""):gmatch('"(%u%u%u)":([%d%.]+)') do
      got[code:lower()] = tonumber(rate)
      count = count + 1
    end
    -- None came (offline): say so, and ask again on the next try.
    rates.value = (status == 0 and count > 0) and got or { failed = true }
  end)
end

local function currency_pair(text)
  local n, from, to = split_conversion(text)
  if n and currencies[from or ""] and currencies[to or ""] then return n, from, to end
end

-- When the text asks for a currency, the rates are fetched (from the
-- typing's handler: a build can't start commands).
function rates_for(text)
  if currency_pair(text) then fetch_rates() end
end

local function exchange(text)
  local n, from, to = currency_pair(text)
  if not n then return nil end
  local r = rates.value
  if not r then return false end -- Asked; it shows when they come.
  if r.failed then return "failed" end
  if not r[from] or not r[to] then return nil end
  return n / r[from] * r[to], to
end

-- The answer to what's typed, if it has one: { value (to copy), text, detail, icon }.
local function answer(text)
  if text == "" then return nil end
  local value, to = exchange(text)
  if value == false then
    return { text = "\u{2026}", detail = "Fetching today's rates", icon = icons.money }
  elseif value == "failed" then
    return { text = "No rates", detail = "Couldn't fetch today's rates: offline?", icon = icons.money }
  elseif value then
    local shown = trim(math.floor(value * 100 + 0.5) / 100)
    return { value = shown, text = shown .. " " .. to:upper(), detail = text:upper() .. " at today's rate",
             icon = icons.money }
  end
  value, to = convert(text)
  if value then
    local shown = trim(math.floor(value * 1e4 + 0.5) / 1e4)
    return { value = shown, text = shown .. " " .. to, detail = text, icon = icons.convert }
  end
  value = calculate(text)
  if value then
    local shown = trim(value)
    if shown then return { value = shown, text = "= " .. shown, detail = text, icon = icons.calc } end
  end
  return nil
end

-- Settings' pages, and what's on them.

local settings_pages = {
  { "appearance", "Appearance", "palette", "mode dark light theme glass blur tint corners font motion animation colour colors" },
  { "bar", "Bar", "toolbar", "taskbar workspaces clock seconds date island media playing status battery volume height" },
  { "notifications", "Notifications", "notifications", "do not disturb dnd cards history timeout" },
  { "wallpaper", "Wallpaper", "wallpaper", "background image folder fit fill" },
  { "windows", "Windows", "select_window", "gaps borders tiling floating focus" },
  { "screenshots", "Screenshots", "screenshot_region", "shot capture folder" },
  { "devices", "Devices", "devices", "keyboard pointer mouse touchpad sound bluetooth wifi" },
  { "login", "Login screen", "login", "greeter users session" },
  { "about", "About", "info", "version system" },
}

local function settings_matches(text)
  local list = {}
  if #text < 2 then return list end
  local q = text:lower()
  for _, page in ipairs(settings_pages) do
    if page[2]:lower():find(q, 1, true) or page[4]:find(q, 1, true) then list[#list + 1] = page end
  end
  return list
end

-- Files under home, from three letters: looked for once typing pauses.

local file_timer
function look_for_files(text)
  if file_timer then file_timer:stop() file_timer = nil end
  if #text < 3 or text:find("[%*%?%[/]") then
    found_files.value = { query = text, list = {} }
    return
  end
  file_timer = callia.after(0.25, function()
    file_timer = nil
    exec.run("cd ~ && timeout 2 find . -maxdepth 5 -not -path '*/.*' -iname " .. quote("*" .. text .. "*")
             .. " 2>/dev/null | head -n 8", function(output)
      if query.value ~= text then return end
      local list = {}
      for line in (output or ""):gmatch("[^\n]+") do
        local path = line:gsub("^%./", "")
        list[#list + 1] = { path = path, name = path:match("([^/]+)$") or path, folder = path:match("^(.*)/[^/]+$") }
      end
      found_files.value = { query = text, list = list }
    end)
  end)
end

-- Everything for what's typed, in sections, and the flat order the
-- selection moves through.

local function gather()
  local text = query.value
  local sections, flat = {}, {}
  local function add(title, items)
    if #items == 0 then return end
    sections[#sections + 1] = { title = title, items = items }
    for _, item in ipairs(items) do flat[#flat + 1] = item end
  end
  local a = answer(text)
  if a then add(false, { { kind = "answer", answer = a, id = "answer" } }) end
  local found = apps.search(text, { limit = 40, commands = text ~= "" })
  local app_items, command_items = {}, {}
  for _, r in ipairs(found) do
    local item = { kind = r.command and "command" or "app", result = r, id = "r" .. r.id }
    if not r.command then app_items[#app_items + 1] = item
    elseif #command_items < 5 then command_items[#command_items + 1] = item end
  end
  add("Apps", app_items)
  local pages = {}
  for _, page in ipairs(settings_matches(text)) do
    pages[#pages + 1] = { kind = "settings", page = page, id = "s:" .. page[1] }
  end
  add("Settings", pages)
  local files = {}
  if found_files.value.query == text then
    for _, f in ipairs(found_files.value.list) do files[#files + 1] = { kind = "file", file = f, id = "f:" .. f.path } end
  end
  add("Files", files)
  add("Commands", command_items)
  return sections, flat
end

local function chosen_item()
  local _, flat = gather()
  return flat[math.min(selected.value, #flat)]
end

-- Doing

local function done(ok, why)
  if ok then close() else message.value = why end
end

local function activate(item)
  if not item then return end
  if item.kind == "answer" then
    if item.answer.value then
      exec.run("wl-copy -- " .. quote((item.answer.value:gsub("\u{2009}", ""))))
      close()
    end
  elseif item.kind == "app" or item.kind == "command" then
    done(apps.launch(item.result.id))
  elseif item.kind == "settings" then
    done(apps.run("CALLIA_SETTINGS_PAGE=" .. item.page[1] .. " callia app settings"))
  elseif item.kind == "file" then
    done(apps.run("cd ~ && xdg-open " .. quote(item.file.path)))
  end
end

local function run_typed()
  if query.value == "" then return end
  done(apps.run(query.value))
end

local function move(by)
  local _, flat = gather()
  if #flat == 0 then return end
  selected.value = math.max(1, math.min(#flat, selected.value + by))
end

local function on_key(key, mods)
  local ctrl = mods.ctrl
  if key == "Escape" then close()
  elseif key == "Return" and mods.shift then run_typed()
  elseif key == "Return" then activate(chosen_item())
  elseif key == "Down" or (ctrl and (key == "n" or key == "j")) then move(1)
  elseif key == "Up" or (ctrl and key == "p") then move(-1)
  elseif key == "Page_Down" then move(6)
  elseif key == "Page_Up" then move(-6)
  elseif key == "Tab" then
    local item = chosen_item()
    if item and item.result then query.value = item.result.name
    elseif item and item.file then query.value = item.file.name end
  elseif ctrl and key == "u" then query.value = "" look_for_files("")
  else return false
  end
  return true
end

-- Pieces

-- An icon's badge: a circle, a rounded square when its row is selected.
local function badge(content, on)
  return Box {
    width = 40, height = 40, radius = style.round(on and 14 or 20), justify = "center", align = "center",
    background = on and style.primary or style.secondary_container,
    animate = { radius = style.quick, background = style.soft },
    content,
  }
end

local function leading(item, on)
  local ink = on and style.on_primary or style.on_secondary_container
  if item.kind == "app" then
    local r = item.result
    if r.icon then
      return Box { width = 40, height = 40, justify = "center", align = "center", Image { r.icon, width = 34, height = 34 } }
    end
    return badge(ui.text((r.name:match("[%w]") or "?"):upper(), { size = 16, weight = "bold", color = ink }), on)
  elseif item.kind == "command" then
    return badge(Icon { icons.console, size = 20, color = ink }, on)
  elseif item.kind == "settings" then
    return badge(Icon { item.page[3], size = 20, color = ink }, on)
  end
  return badge(Icon { item.file.name:find("%.") and icons.file or icons.folder, size = 20, color = ink }, on)
end

local function texts(item)
  if item.kind == "app" or item.kind == "command" then
    local r = item.result
    local sub = r.command and "Command"
      or r.terminal and ((r.generic and (r.generic .. " \u{00b7} ") or "") .. "Terminal") or r.generic
    return r.name, sub
  elseif item.kind == "settings" then
    return item.page[2], "Settings"
  end
  return item.file.name, item.file.folder and ("~/" .. item.file.folder) or "~"
end

local function row(item, index, chosen)
  local title, sub = texts(item)
  local ink = chosen and style.on_secondary_container or style.on_surface
  -- The secondary container is one indicator that travels from row to row
  -- as the selection moves (ui.indicator), its corners tighter.
  return Box {
    id = item.id, height = row_height, radius = style.round(chosen and 18 or row_height / 2),
    self = "stretch", cursor = "pointer",
    background = style.clear,
    hovered = not chosen and { background = style.hover(style.surface, style.on_surface) } or nil,
    pressed = { radius = style.round(10), scale = 0.98 },
    enter = style.stagger_from,
    animate = style.stagger(math.min(index, 8), { background = style.soft, radius = style.quick, scale = style.quick }),
    on_click = function() activate(item) end,
    chosen and ui.indicator("launcher:indicator", style.round(18), style.secondary_container) or nil,
    Row {
    id = item.id .. ":content", self = "stretch", padding = { 0, 8 }, gap = 14, align = "center",
    leading(item, chosen),
    Column {
      grow = 1, gap = 1,
      ui.text(title, { size = 15, weight = "medium", max_width = width - 150, wrap = true, max_lines = 1, color = ink }),
      sub and ui.text(sub, { size = 12, max_width = width - 150, wrap = true, max_lines = 1,
                             color = chosen and style.on_secondary_container or style.on_variant }) or false,
    },
    chosen and Icon { icons.enter, size = 18, color = ink, enter = { opacity = 0, translate_x = -6 } } or false,
    },
  }
end

-- The answer: a card of its own, the number large.
local function answer_card(item, chosen)
  local a = item.answer
  local ink = chosen and style.on_primary_container or style.on_surface
  return Row {
    id = "answer", self = "stretch", padding = { 14, 18 }, gap = 16, align = "center",
    radius = style.round(24), cursor = a.value and "pointer" or nil,
    background = chosen and style.primary_container or style.container_high,
    animate = { background = style.soft },
    enter = { opacity = 0, scale = 0.97 },
    on_click = function() activate(item) end,
    Box {
      width = 48, height = 48, shape = "cookie9", justify = "center", align = "center",
      background = chosen and style.primary or style.secondary_container, animate = { background = style.soft },
      Icon { a.icon, size = 24, color = chosen and style.on_primary or style.on_secondary_container },
    },
    Column {
      grow = 1, gap = 0,
      Text { a.text, font = style.font, size = 28, weight = 650, stretch = 75, round = 100, color = ink,
             wrap = true, max_lines = 1 },
      ui.text(a.detail, { size = 12, color = chosen and style.on_primary_container or style.on_variant,
                          max_width = width - 200, wrap = true, max_lines = 1 }),
    },
    a.value and chosen and Row {
      gap = 6, align = "center", enter = { opacity = 0 },
      Icon { icons.copy, size = 16, color = ink },
      ui.text("Copy", { size = 12, weight = "semibold", color = ink }),
    } or false,
  }
end

local function results()
  local sections, flat = gather()
  if #flat == 0 then
    local typed = query.value
    return ui.empty {
      id = "empty", icon = typed == "" and "apps" or "search_off",
      title = typed == "" and "No applications" or ("Nothing for \u{201c}" .. typed .. "\u{201d}"),
      text = typed ~= "" and "Shift+Enter runs it as a command" or nil,
    }
  end
  local chosen = flat[math.min(selected.value, #flat)]
  local index, column = 0, { gap = 4, align = "stretch", padding = { 0, 6, 0, 0 } }
  for _, section in ipairs(sections) do
    if section.title then
      column[#column + 1] = Row {
        id = "h:" .. section.title, padding = { 8, 12, 2, 12 },
        ui.text(section.title, { size = 12, weight = "semibold", color = style.primary }),
      }
    end
    for _, item in ipairs(section.items) do
      index = index + 1
      column[#column + 1] = item.kind == "answer" and answer_card(item, item == chosen) or row(item, index, item == chosen)
    end
  end
  return Scroll { id = "results", max_height = max_height, follow = chosen and chosen.id or nil, Column(column) }
end

local function key_cap(label)
  return Box {
    height = 20, padding = { 0, 6 }, radius = style.round(6), background = style.container_high,
    ui.text(label, { size = 11, weight = "semibold", color = style.on_variant }),
  }
end

local function footer()
  local _, flat = gather()
  local item = flat[math.min(selected.value, #flat)]
  local verb = item and (item.kind == "answer" and "copy" or "open") or "open"
  local total = #flat
  return Row {
    id = "footer", height = 28, padding = { 0, 8 }, gap = 6, align = "center",
    message.value and ui.text(message.value, { size = 12, color = style.danger })
      or ui.text(total == 1 and "1 match" or (total .. " matches"), { size = 12, color = style.on_variant }),
    Spacer {},
    key_cap("\u{21b5}"), ui.text(verb, { size = 11, color = style.on_variant }),
    Box { width = 6 },
    key_cap("\u{21e7}\u{21b5}"), ui.text("run", { size = 11, color = style.on_variant }),
    Box { width = 6 },
    key_cap("esc"), ui.text("close", { size = 11, color = style.on_variant }),
  }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = -1,
  output = "focused",
  keyboard = "exclusive",
  namespace = "callia-launcher",
  visible = function() return open.value end,
  on_key = on_key,

  ui.scrim { opacity = 0.6 },

  -- Over the scrim, so a click anywhere but the card closes.
  Column {
    self = "stretch",
    align = function() return from_start() and "start" or "center" end,
    justify = function() return from_start() and "end" or "start" end,
    padding = function() return from_start() and { 0, 0, above_taskbar, 8 } or { 120, 0, 0, 0 } end,
    on_click = close,
    cursor = "default",
    Column {
      id = "card",
      on_click = function() end, -- Clicks on the card stay on it.
      cursor = "default",
      width = width, padding = 12, gap = 8, radius = style.round(32),
      background = style.surface,
      border = 1, border_color = style.outline,
      shadow = style.shadow_high,
      clip = true,
      -- Grows from its top edge on opening, and shrinks back on closing; from
      -- the start button, out of its bottom-left corner.
      origin_x = function() return from_start() and 0 or 0.5 end,
      origin_y = function() return from_start() and 1 or 0 end,
      enter = modal.enter, exit = modal.exit, animate = modal.animate,

      -- The search field: Material 3's search bar.
      Row {
        id = "field",
        height = 56, radius = style.round(28), padding = { 0, 8, 0, 20 }, gap = 12, align = "center",
        background = style.container_high,
        Icon { icons.search, size = 22, color = style.on_variant },
        Input {
          id = "query",
          grow = 1, size = 17, font = style.font,
          value = function() return query.value end,
          placeholder = "Search apps, settings, files; or 2+2, 10 km to mi, 5 usd to eur",
          focus = true,
          on_change = function(text)
            query.value, selected.value, message.value = text, 1, nil
            look_for_files(text)
            rates_for(text)
          end,
        },
        function()
          if query.value == "" then return nil end
          return ui.icon_button { icons.close, id = "clear", size = 40,
                                  on_click = function() query.value = "" look_for_files("") end }
        end,
      },

      results,
      footer,
    },
  },
}
