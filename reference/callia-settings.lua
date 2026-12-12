-- Settings: the desktop's options in one window, each written to its own
-- file as you change it, so what reads that file follows at once:
--
--   Appearance, Bar, Notifications   callia.conf (beside the components)
--   Wallpaper                        wall.conf and the wallpaper itself
--   Windows                          dwl.conf (dwl reads it again on save)
--   Screenshots                      shot.conf
--   Devices                          the panels for sound, Bluetooth and Wi-Fi
--   Login screen                     /etc/login.conf and the theme's options,
--                                    applied through pkexec; your look's sharing
--
-- Run it with `callia app settings`, or from the launcher. The files keep
-- their comments and everything this window doesn't show.

local ui = require "ui"
local conf = require "conf"
local transitions = require "transitions"

local home = os.getenv("HOME") or ""
local function xdg(variable, fallback)
  local value = os.getenv(variable)
  if value and value:sub(1, 1) == "/" then return value end
  return home .. "/" .. fallback
end
local config_home = xdg("XDG_CONFIG_HOME", ".config")
local state_home = xdg("XDG_STATE_HOME", ".local/state")
local cache_home = xdg("XDG_CACHE_HOME", ".cache")

local paths = {
  callia = conf.path,
  livia = config_home .. "/livia/livia.conf",
  wall = config_home .. "/wall/wall.conf",
  shot = config_home .. "/shot/shot.conf",
  dnd = state_home .. "/callia/notifications",       -- Do not disturb, as callia keeps it.
  selection = state_home .. "/wall/selection",      -- The wallpaper and its mode, as wall keeps them.
  colors = cache_home .. "/wall/colors.conf",       -- The palette wall made: its seed and variant.
}

-- Each file as a state: a binding that reads one builds again when it changes.
local watched = {}
for name, path in pairs(paths) do watched[name] = files.read(path) end

local reading -- While the index asks a row what it shows: the keys its get()s read.
local function get(file, section, key, default)
  if reading and type(key) == "string" then reading[#reading + 1] = "[" .. section .. "] " .. key end
  return conf.value(conf.parse(watched[file].value), section, key, default)
end

-- The config keys f() reads ("[bar] style [bar] edge"), for the search;
-- f is a row's value(), only read.
local function keys_of(f)
  if type(f) ~= "function" then return nil end
  reading = {}
  pcall(f)
  local found, seen, list = reading, {}, {}
  reading = nil
  for _, k in ipairs(found) do if not seen[k] then seen[k] = true list[#list + 1] = k end end
  -- More than a few: it shows a mix (a preview), no key of its own.
  return #list > 0 and #list <= 3 and table.concat(list, " ") or nil
end
local function set(file, section, key, value)
  conf.set(paths[file], section, key, value)
end

local function quote(text) return "'" .. tostring(text):gsub("'", "'\\''") .. "'" end

-- What was just done, at the bottom of the window a few seconds, with Undo
-- when it can be undone.
local toasts = ui.toasts()
local spinner = ui.loading()

local icons = {
  -- Material Symbols, by name.
  pick = "expand_more", search = "search",
  mode = "contrast", appearance = "palette", bar = "toolbar", notifications = "notifications", wallpaper = "wallpaper",
  windows = "select_window", screenshots = "screenshot_region", devices = "devices", about = "info",
  glass = "blur_on", blur = "blur_medium", tint = "format_color_fill", opacity = "opacity", corners = "rounded_corner",
  font = "match_case", mono = "code", motion = "animation", speed = "speed", springs = "airwave",
  reduced = "motion_photos_off", opening = "open_in_full", travel = "swipe_right", morph = "category",
  waves = "graphic_eq", rolling = "pin",
  dock = "dock_to_bottom", edge = "border_bottom", align = "align_horizontal_center", running = "more_horiz",
  pin = "keep", edit = "edit",
  shape = "interests", numbers = "123", height = "height", titles = "title", icon_size = "photo_size_select_large", clock = "schedule", seconds = "timer",
  dnd = "do_not_disturb_on", timer = "timer", stack = "stacks", history = "history",
  image = "image", fit = "fit_screen", transition = "transition_fade", colour = "format_color_fill", folder = "folder", subfolders = "folder_open",
  gaps = "padding", inner = "border_inner", outer = "border_outer", smart = "auto_awesome",
  border = "border_style", palette = "palette",
  clipboard = "content_paste", bell = "notifications", open = "image", pointer = "arrow_selector_tool",
  sound = "volume_up", bluetooth = "bluetooth", wifi = "wifi", chevron = "chevron_right",
  file = "description", workspaces = "space_dashboard", battery = "battery_full", date = "calendar_today",
  media = "music_note", percent = "percent", network = "lan",
  login = "login", users = "group", account = "person", session = "monitor",
  keyboard = "keyboard", play = "play_arrow", reset = "restart_alt", warning = "warning", check = "check",
}

-- Writes from a slider wait until it's been still a moment.
local pending = {}
local function later(id, f)
  if pending[id] then pending[id]:stop() end
  pending[id] = callia.after(0.25, function() pending[id] = nil f() end)
end

-- 0.50 as "0.5", 1.00 as "1".
local function format(value)
  local text = string.format("%.2f", value):gsub("0+$", ""):gsub("%.$", "")
  return text
end
local function percent(value) return math.floor(value * 100 + 0.5) .. "%" end

-- Search: every row and section a page makes is indexed as the page is
-- made (index_page says whose), with the id its row has; a result opens
-- the page, scrolls to the row (callia.show) and lights it a moment.
local index, index_page = {}, nil
-- keys: the config keys it sets, "[section] key", found by the search too.
local function index_add(title, id, subtitle, keys)
  if not index_page or type(title) ~= "string" or title == "" then return end
  index[#index + 1] = { page = index_page, title = title, id = id,
                        subtitle = type(subtitle) == "string" and subtitle or nil, keys = keys }
end
local flash = state(nil)
local removing_avatar = state(false) -- Login › You: Remove asking.
local current -- The page shown (callia.keep), made with the pages; rows that open another page set it.
local function flashed(id) return id ~= nil and flash.value == id end

-- ui.section's headings, as the pages make them.
-- The rows made since the last section are its own: in a collapsible one
-- a result opens it first.
local plain_section = ui.section
local sectioned = 0
ui.section = function(t)
  if t.collapsible then
    for i = sectioned + 1, #index do index[i].fold = t.id or t[1] end
  end
  index_add(t[1], t.id)
  sectioned = #index
  return plain_section(t)
end

-- A row with a switch: on() reads it, set(on) writes it.
local function switch_row(t)
  index_add(t.title, t.id, t.subtitle, t.keys or keys_of(t.on))
  return function()
    local on = t.on()
    return ui.row {
      id = t.id, title = t.title, leading = t.icon, info = t.info, selected = flashed(t.id),
      subtitle = type(t.subtitle) == "function" and t.subtitle(on) or t.subtitle,
      trailing = ui.switch { id = t.id .. ":switch", on = on, on_change = t.set },
    }
  end
end

-- A row with a slider from low to high: value() reads it, set(v) writes it
-- once the slider rests. What it shows while dragged runs ahead of the file,
-- until the file changes.
local function slider_row(t)
  index_add(t.title, t.id, type(t.subtitle) == "string" and t.subtitle or nil, t.keys or keys_of(t.value))
  local live = state(nil)
  callia.on_change(function() return watched[t.file].value or "" end, function() live.value = nil end)
  return function()
    local value = live.value or t.value()
    local span = t.high - t.low
    return ui.row {
      id = t.id, title = t.title, leading = t.icon, info = t.info, selected = flashed(t.id),
      subtitle = t.describe(value),
      trailing = ui.slider {
        id = t.id .. ":slider", width = 220, step = (t.step or 0.01) / span,
        value = (value - t.low) / span,
        -- While dragged, the bubble shows the setting's own value.
        bubble = function(fraction) return (t.bubble or format)(t.low + fraction * span) end,
        on_change = function(fraction)
          local v = t.low + fraction * span
          live.value = v
          later(t.id, function() t.set(v) end)
        end,
      },
    }
  end
end

-- A row with choices: options { { value, "Label" } }, compared as strings.
local function choice_row(t)
  index_add(t.title, t.id, t.subtitle, t.keys or keys_of(t.value))
  return function()
    return ui.row {
      id = t.id, title = t.title, leading = t.icon, info = t.info, selected = flashed(t.id),
      subtitle = type(t.subtitle) == "function" and t.subtitle() or t.subtitle,
      trailing = ui.segmented { id = t.id .. ":choice", value = tostring(t.value()), options = t.options,
                                on_change = t.set },
    }
  end
end

-- A row with a number stepper: value() reads it, set(v) writes it.
local function stepper_row(t)
  index_add(t.title, t.id, t.subtitle, t.keys or keys_of(t.value))
  return function()
    local value = math.floor(tonumber(t.value()) or t.min or 0)
    return ui.row {
      id = t.id, title = t.title, leading = t.icon, info = t.info, selected = flashed(t.id),
      subtitle = type(t.subtitle) == "function" and t.subtitle(value) or t.subtitle,
      trailing = ui.stepper { id = t.id .. ":stepper", value = value, min = t.min, max = t.max, step = t.step,
                              format = t.format, on_change = function(v) t.set(tostring(v)) end },
    }
  end
end

-- The page's width: the window's less the sidebar and the page's margins.
-- Pages lay themselves out by it, so they rebuild on a resize.
-- The sidebar folds to a rail of icons below 1100 px of window, or when
-- folded by hand (kept between runs).
local folded = callia.keep("folded", false)
local function rail_mode() return folded.value or (screen.width or 880) < 1100 end
local picking = state(nil) -- The key of the font being picked: its sheet is open.
-- The side sheet's width. The page lays itself out on the width it will
-- have once the sheet is open, not on the one animating there.
local function sheet_width() return math.floor(math.max(300, math.min(360, (screen.width or 880) * 0.28))) end
local function page_width()
  local sheet = picking.value and sheet_width() + 12 or 0
  return math.max(360, (screen.width or 880) - (rail_mode() and 88 or 220) - 68 - sheet)
end

-- Cells into rows of cols.
local function grid_of(cells, cols, gap)
  local rows, row = { gap = gap, align = "start" }, nil
  for i, cell in ipairs(cells) do
    if (i - 1) % cols == 0 then row = { gap = gap, align = "stretch" }; rows[#rows + 1] = row end
    row[#row + 1] = cell
  end
  for i, r in ipairs(rows) do rows[i] = Row(r) end
  return Column(rows)
end

-- A row with a text field, written on Enter.
local function field_row(t)
  index_add(t.title, t.id, t.subtitle, t.keys or keys_of(t.value))
  return function()
    return ui.row {
      id = t.id, title = t.title, leading = t.icon, subtitle = t.subtitle, selected = flashed(t.id),
      trailing = Row {
        gap = 6,
        -- Narrower on a narrow page, so the row's title keeps its room.
        ui.field { id = t.id .. ":field", width = math.min(t.width or 260, math.max(120, page_width() - 250)),
                   value = t.value(),
                   placeholder = t.placeholder, on_submit = t.set },
        t.extra,
      },
    }
  end
end

-- A row that opens something.
local function link_row(t)
  index_add(t.title, t.id, t.subtitle)
  return ui.row {
    id = t.id, title = t.title, leading = t.icon, subtitle = t.subtitle, on_click = t.on_click,
    selected = flashed(t.id),
    trailing = Icon { icons.chevron, size = 18, color = style.on_variant },
  }
end

local function label(key)
  local text = key:gsub("_", " ")
  return text:sub(1, 1):upper() .. text:sub(2)
end

-- The menu of a choice with many options, one open at a time.
local menu = state(nil)
local function menu_button(id, value, options, on_change, shown)
  -- One menu open at a time: ui.menu's open state, as this one's id in menu.
  local open = setmetatable({}, {
    __index = function(_, key) if key == "value" then return menu.value == id end end,
    __newindex = function(_, key, v) if key == "value" then menu.value = v and id or nil end end,
  })
  local entries = { open = open, id = id .. ":menu", place = "below", width = 200, max_height = 400 }
  for _, option in ipairs(options) do
    entries[#entries + 1] = { option[2], selected = option[1] == value, on_click = function() on_change(option[1]) end }
  end
  return Box {
    ui.button { shown or value, icon = icons.pick, id = id .. ":button",
                on_click = function() menu.value = menu.value ~= id and id or nil end },
    ui.menu(entries),
  }
end

-- Appearance: callia.conf's [style], [font] and [animation].

local function style_slider(t)
  t.file = "callia"
  t.value = function() return theme[t.id] end
  t.set = function(v) set("callia", "style", t.id, format(v)) end
  t.keys = "[style] " .. t.id
  return slider_row(t)
end

-- The font picker: a side sheet that pushes the page (the window's sheet
-- slot), the installed families in a Scroll of items, each name with a
-- sample in its own font. Choosing one puts it first and keeps the
-- fallbacks after it.
local font_search = state("")

-- What each picker picks: current() the font in use (fallbacks after a
-- comma), choose(name), mono for monospace families only. Others than
-- callia.conf's two are added by the pages that have them.
local font_targets = {
  sans = { title = "Interface font", current = function() return theme.sans end },
  mono = { title = "Monospace font", current = function() return theme.font end, mono = true },
}
for key, target in pairs(font_targets) do
  target.choose = function(name)
    local now = get("callia", "font", key, "")
    local rest = now:match("^[^,]*,(.*)$")
    set("callia", "font", key, rest and (name .. "," .. rest) or name)
  end
end

local function choose_font(key, name)
  local target = font_targets[key]
  local before = target.current and target.current() or nil
  target.choose(name)
  if before and before ~= "" then
    local first = before:match("^%s*([^,:]*)") or before
    if first:lower() ~= name:lower() then
      toasts.show((target.title or "Font") .. ": " .. name,
                  { icon = "match_case", action = "Undo", on_action = function() target.choose(first) end })
    end
  end
end

local function font_choice(name)
  local key = picking.value
  local using = font_targets[key] and font_targets[key].current() or ""
  local first = (using:match("^%s*([^,:]*)") or ""):lower()
  local chosen = first == name:lower()
  return Row {
    height = 40, padding = { 0, 14 }, gap = 10, radius = style.round(20), cursor = "pointer",
    background = chosen and style.secondary_container or style.clear,
    hovered = { background = style.hover(chosen and style.secondary_container or style.container_high,
                                         chosen and style.on_secondary_container or style.on_surface) },
    animate = { background = style.soft },
    on_click = function() choose_font(key, name) end,
    chosen and Icon { "check", size = 18, color = style.on_secondary_container } or nil,
    ui.text(name, { size = 14, grow = 1, weight = chosen and "semibold" or nil,
                    color = chosen and style.on_secondary_container or style.on_surface }),
    Text { "Aa", font = name, size = 17, color = chosen and style.on_secondary_container or style.on_variant },
  }
end

local function font_name(name) return name end

local function font_matches(kind)
  local words = font_search.value:lower()
  local list = fonts.families(font_targets[kind] and font_targets[kind].mono and "mono" or nil)
  if words == "" then return list end
  local found = {}
  for _, name in ipairs(list) do
    if name:lower():find(words, 1, true) then found[#found + 1] = name end
  end
  return found
end

local function font_picker(key)
  return function()
    return ui.icon_button { icons.pick, id = key .. ":pick", selected = picking.value == key,
                            on_click = function()
                              font_search.value = ""
                              picking.value = picking.value ~= key and key or nil
                            end }
  end
end

-- The font sheet's body, for the key being picked.
-- Sheets other than the fonts', by key: each returns { title, subtitle, ... }.
local sheets = {}

local function font_sheet(key)
  local target = font_targets[key] or {}
  return {
    title = target.title or "Font",
    subtitle = (target.current and target.current() or ""):match("^%s*([^,:]*)") or "",
    ui.search { id = "font-search", height = 44, placeholder = "Search fonts", focus = true,
                value = font_search.value, background = style.container_high,
                on_change = function(text) font_search.value = text end },
    function()
      local list = font_matches(key)
      if #list == 0 then
        return ui.empty { icon = "font_download_off", title = "No font is called that",
                          text = "Fonts installed for fontconfig are listed" }
      end
      -- A new search starts at the top: its own Scroll. It opens at the font in use.
      local using = target.current and target.current() or ""
      local first = (using:match("^%s*([^,:]*)") or ""):lower()
      local at
      for i, name in ipairs(list) do if name:lower() == first then at = i break end end
      return Scroll { id = "fonts:" .. key .. ":" .. font_search.value, grow = 1, fade = style.edge_fade, gap = 2, items = list,
                      row = font_choice, key = font_name, row_height = 40, start = at }
    end,
  }
end

local function font_row(t)
  return field_row {
    extra = font_picker(t.key),
    id = t.key .. "-font", title = t.title, icon = t.icon, width = 240,
    subtitle = t.subtitle,
    value = function() return get("callia", "font", t.key, "") end,
    placeholder = t.default,
    set = function(text)
      text = text:gsub("^%s+", ""):gsub("%s+$", "")
      if text == "" then text = t.default end
      if text:find(":", 1, true) then return end -- Not a family: fontconfig's own options.
      set("callia", "font", t.key, text)
    end,
  }
end

-- Appearance: the colours lead, as a pane whose preview tries on the
-- variant under the pointer; frosted glass and reduced motion are tiles;
-- the rest are rows.

local variants = {
  { "tonal_spot", "Tonal spot", "The wallpaper's colour, calmed" },
  { "vibrant", "Vibrant", "The colour at full strength" },
  { "expressive", "Expressive", "Hues turned from the wallpaper's for contrast" },
  { "neutral", "Neutral", "Nearly grey, a hint of the colour" },
  { "monochrome", "Monochrome", "Greys only" },
}
local variant_named = {}
for _, v in ipairs(variants) do variant_named[v[1]] = v end
local variant_hover = state(nil)

local function current_variant()
  return get("wall", "colors", "variant", get("colors", "scheme", "variant", "tonal_spot"))
end

-- A small window drawn in scheme s: what a variant looks like on the
-- desktop, before it's chosen.
local function scheme_preview(s, width, height)
  local function dot(c) return Box { width = 10, height = 10, shape = "circle", background = c } end
  return Column {
    id = "scheme-preview", width = width, height = height, radius = style.round(23), clip = true, padding = 14, gap = 10,
    background = s.surface, animate = { background = style.soft }, align = "stretch",
    Row { height = 30, radius = style.round(15), padding = { 0, 12 }, gap = 6, align = "center",
          background = s.surface_container, animate = { background = style.soft },
          dot(s.primary), dot(s.on_surface_variant), dot(s.on_surface_variant), Spacer {},
          Text { "12:40", font = style.font .. ":bold", size = 12, color = s.on_surface } },
    Row { grow = 1, gap = 10, align = "stretch",
      Column { grow = 1, width = 0, radius = style.round(17), padding = 12, gap = 8,
               background = s.surface_container_high, animate = { background = style.soft },
               Text { "Good evening", font = style.font .. ":bold", size = 15, color = s.on_surface },
               Text { "Three notifications", font = style.font, size = 12, color = s.on_surface_variant },
               Spacer {},
               Row { gap = 6, align = "center",
                     Box { height = 28, radius = style.round(14), padding = { 0, 12 }, justify = "center", align = "center",
                           background = s.primary, animate = { background = style.soft },
                           Text { "Open", font = style.font .. ":semibold", size = 12, color = s.on_primary } },
                     Box { height = 28, radius = style.round(14), padding = { 0, 12 }, justify = "center", align = "center",
                           background = s.secondary_container, animate = { background = style.soft },
                           Text { "Later", font = style.font .. ":semibold", size = 12, color = s.on_secondary_container } } } },
      Column { width = math.floor(width * 0.3), gap = 10, align = "stretch",
               Box { grow = 1, radius = style.round(17), justify = "center", align = "center",
                     background = s.tertiary_container, animate = { background = style.soft },
                     Icon { "music_note", size = 22, color = s.on_tertiary_container } },
               Box { grow = 1, radius = style.round(17), justify = "center", align = "center",
                     background = s.primary_container, animate = { background = style.soft },
                     Icon { "wifi", size = 22, color = s.on_primary_container } } },
    },
  }
end

local function mode_control(width)
  return ui.segmented {
    id = "mode:choice", value = get("callia", "style", "mode", "dark"),
    options = { { "dark", "Dark", "dark_mode" }, { "light", "Light", "light_mode" }, { "auto", "Auto", "brightness_auto" } },
    on_change = function(v) set("callia", "style", "mode", v) end,
  }
end

local function colours_pane()
  local width = page_width()
  local inner = width - 40
  local chosen = current_variant()
  local shown = variant_hover.value or chosen
  local seed = get("colors", "scheme", "seed", style.primary)
  local mode = get("callia", "style", "mode", "dark")
  local said
  if variant_hover.value and variant_named[variant_hover.value] then
    local v = variant_named[variant_hover.value]
    said = v[2] .. ": " .. v[3]
  else
    local v = variant_named[chosen] or variants[1]
    said = v[2] .. " · from your wallpaper · "
      .. (mode == "auto" and ("light from " .. theme.light_at .. " to " .. theme.dark_at .. ", " .. theme.mode .. " now")
          or theme.mode)
  end

  local beside = inner >= 600
  local preview_w = beside and math.floor(math.min(340, inner * 0.45)) or inner
  local grid_w = beside and inner - preview_w - 16 or inner
  local gap = 8
  local cols, cell_w = ui.cells(#variants, grid_w, 120, 220, gap)
  local cells = {}
  for _, v in ipairs(variants) do
    local s = callia.scheme(seed, theme.dark, v[1])
    local on = v[1] == chosen
    local ink = on and style.on_secondary_container or style.on_surface
    local swatch = { gap = 4 }
    for _, role in ipairs { "primary", "secondary", "tertiary", "primary_container" } do
      swatch[#swatch + 1] = Box { width = 18, height = 18, shape = "circle", background = s[role] }
    end
    cells[#cells + 1] = Column {
      id = "variant:" .. v[1], width = cell_w, height = 76, radius = style.round(17), padding = { 12, 12 }, gap = 8,
      justify = "center", cursor = "pointer",
      background = on and style.secondary_container or style.container_high, ring = on and 2.5 or 0,
      hovered = { background = style.hover(on and style.secondary_container or style.container_high, ink) },
      pressed = style.squeeze(17), animate = { background = style.soft, ring = style.soft, scale = style.quick, radius = style.quick },
      on_hover = function(inside)
        if inside then variant_hover.value = v[1]
        elseif variant_hover.value == v[1] then variant_hover.value = nil end
      end,
      on_click = function()
        set("wall", "colors", "variant", v[1])
        exec.run("wall --reload")
      end,
      Row(swatch),
      ui.text(v[2], { size = 13, weight = "semibold", color = ink }),
    }
  end
  local preview = scheme_preview(callia.scheme(seed, theme.dark, shown), preview_w, beside and 200 or 180)
  local grid = grid_of(cells, cols, gap)
  local narrow_header = inner < 560
  return ui.pane {
    id = "colours-pane", width = page_width(), trailing_width = narrow_header and 0 or 270, title = "Colours", icon = icons.appearance,
    shape = theme.dark and "cookie9" or "sunny", subtitle = said,
    trailing = not narrow_header and mode_control() or nil,
    narrow_header and mode_control() or nil,
    beside and Row { gap = 16, align = "start", preview, grid } or Column { gap = 16, align = "stretch", preview, grid },
  }
end

local function percent_of(v) return math.floor(v * 100 + 0.5) .. "%" end

local function feature_tiles()
  local width = page_width()
  local gap = 12
  local cols = width >= 2 * 300 + gap and 2 or 1
  local tile_w = math.floor((width - gap * (cols - 1)) / cols)
  local reduced = get("callia", "style", "reduced_motion", false)
  reduced = reduced == true or reduced == "true"
  local cells = {
    ui.feature { id = "feature:glass", width = tile_w, title = "Frosted glass", icon = icons.glass, shape = "flower",
                 on = theme.glass,
                 summary = theme.glass and ("Tint " .. percent_of(theme.tint) .. " · blur " .. percent_of(theme.blur)
                                            .. " · of the wallpaper behind the bar and panels")
                   or "The bar and panels solid; on, they show the wallpaper behind them, blurred",
                 on_change = function(on) set("callia", "style", "glass", tostring(on)) end },
    ui.feature { id = "feature:reduced", width = tile_w, title = "Reduced motion", icon = icons.motion, shape = "soft_burst",
                 on = reduced,
                 summary = reduced and "Things fade instead of moving; no waves, no springs"
                   or "Off: panels grow, selections travel, shapes morph",
                 on_change = function(on) set("callia", "style", "reduced_motion", tostring(on)) end },
  }
  return grid_of(cells, cols, gap)
end

local function appearance()
  -- The glass's own rows, made once and shown while it's on.
  local tint = style_slider { id = "tint", bubble = percent, title = "Tint", icon = icons.tint, low = 0, high = 1,
                              describe = function(v)
                                return percent(v) .. (v < 0.2 and ", very clear" or v > 0.7 and ", nearly solid" or "")
                              end }
  local blur = style_slider { id = "blur", bubble = percent, title = "Blur", icon = icons.blur, low = 0, high = 1,
                              describe = function(v)
                                return percent(v) .. (v < 0.1 and ", nearly sharp" or v > 0.75 and ", only colour shows" or "")
                              end }
  -- Blur what's behind, windows too: callia's [style] compositor_blur and
  -- livia's [effects] blur, which only work together, set together.
  local function blurring()
    return get("callia", "style", "compositor_blur", false) == true
           and tostring(get("livia", "effects", "blur", "")):match("callia") ~= nil
  end
  local behind = switch_row {
    id = "compositor-blur", title = "Blur the windows behind", icon = "blur_linear",
    info = "livia blurs what's under callia's surfaces, so glass shows the windows behind it, not only the wallpaper. It costs the GPU a little; other compositors ignore it.",
    subtitle = function(on) return on and "Panels, cards and the launcher show what's behind them, blurred"
                                     or "Only the bar and the dock, over the wallpaper" end,
    on = blurring,
    set = function(on)
      set("callia", "style", "compositor_blur", tostring(on))
      set("livia", "effects", "blur", on and "callia" or "")
    end,
  }
  -- Each kind of surface's own switch; the floating ones need the windows blurred.
  local function surface_switch(id, title, icon, floating, subtitle)
    return switch_row {
      id = "glass-" .. id, title = title, icon = icon,
      subtitle = function(on)
        if floating and not blurring() then return "Glass once the windows behind are blurred" end
        return on and subtitle or "Solid"
      end,
      on = function() return get("callia", "style", "glass_" .. id, true) end,
      set = function(on) set("callia", "style", "glass_" .. id, tostring(on)) end,
    }
  end
  local surfaces = {
    surface_switch("bar", "The bar", icons.bar, false, "When its Background is Glass (the Bar page)"),
    surface_switch("dock", "The dock", icons.dock, false, "The pill, over the wallpaper"),
    surface_switch("panels", "Panels", "dashboard", true, "The dashboard, calendar, menus and the mixer"),
    surface_switch("notifications", "Notifications", icons.notifications, true, "The cards as they come"),
    surface_switch("launcher", "The launcher", "apps", true, "And the clipboard's"),
    surface_switch("osd", "Volume and brightness", "volume_up", true, "The pill as a level changes"),
  }
  return {
    colours_pane,
    feature_tiles,
    function()
      if not theme.glass then return nil end
      local list = { "Glass", icon = "blur_on", id = "glass-section", tint, blur, behind }
      for _, row in ipairs(surfaces) do list[#list + 1] = row end
      return ui.section(list)
    end,
    ui.section { "Surfaces", icon = "layers",
      style_slider { id = "opacity", bubble = percent, title = "Panel opacity", icon = icons.opacity, low = 0.5, high = 1,
                     describe = function(v) return percent(v) .. " for panels, cards, the launcher and the OSD" end },
      style_slider { id = "roundness", title = "Corners", icon = icons.corners, low = 0, high = 2, step = 0.05,
                     describe = function(v) return v < 0.05 and "Square" or v < 0.75 and "Slightly rounded"
                       or v < 1.25 and "Rounded (the default)" or "Extra round" end },
    },
    ui.section { "Fonts", icon = "match_case",
      font_row { key = "sans", title = "Interface", icon = icons.font, default = "Google Sans Flex",
                 subtitle = "Pick one, or type families in order of preference, then Enter" },
      font_row { key = "mono", title = "Monospace", icon = icons.mono, default = "JetBrains Mono,monospace",
                 subtitle = "For code, and numbers that line up" },
    },
  }
end

-- Animation: callia.conf's [animation] (and [style] reduced_motion). A
-- preview plays each kind of motion over and over while the page shows, so
-- a change shows at once.

local demo = state(0)
local animation_showing = function() return false end -- Set once the pages exist.
callia.every(1.4, function() if animation_showing() then demo.value = demo.value + 1 end end)

local function preview_item(label, widget)
  return Column { gap = 10, align = "center", grow = 1,
                  Box { height = 56, justify = "center", align = "center", widget },
                  ui.text(label, { size = 12, color = style.on_variant }) }
end

local function preview()
  return function()
    local n = demo.value
    local shapes = { "circle", "cookie9", "square", "flower", "cookie4", "pentagon" }
    local open = n % 2 == 0
    return ui.card {
      id = "preview", padding = { 18, 12 },
      Row { gap = 4, align = "center",
        preview_item("Opening", Box { width = 64, height = 48, justify = "center", align = "center",
          open and Box { id = "demo:surface", width = 60, height = 44, radius = style.round(14),
                         background = style.secondary_container, origin_x = 0, origin_y = 0,
                         enter = ui.grow_from({ x = 0, y = 0, width = 16, height = 16, right = 0, bottom = 0 },
                                              { left = 0, top = 0 }) or { opacity = 0 },
                         exit = ui.grow_from({ x = 0, y = 0, width = 16, height = 16, right = 0, bottom = 0 },
                                             { left = 0, top = 0 }, true) or { opacity = 0 },
                         animate = { width = style.slide, height = style.slide, radius = style.slide,
                                     opacity = style.soft, translate_x = style.slide, translate_y = style.slide } }
            or nil }),
        preview_item("Selection", ui.segmented { id = "demo:travel", small = true, value = n % 3,
                                                 options = { { 0, "A" }, { 1, "B" }, { 2, "C" } } }),
        preview_item("Shapes", Box { id = "demo:shape", width = 44, height = 44, shape = shapes[n % #shapes + 1],
                                     background = style.primary, animate = { shape = style.morph } }),
        preview_item("Waves", ui.progress { id = "demo:wave", value = 0.65, width = 110, speed = 0.6 }),
        preview_item("Numbers", ui.roll { tostring(10 + (n * 7) % 90), id = "demo:roll", size = 30, weight = 650,
                                          stretch = 70, round = 100 }),
      },
    }
  end
end

local function animation_key(key)
  return function() return get("callia", "animation", key, true) end
end
local function animation_set(key)
  return function(on) set("callia", "animation", key, tostring(on)) end
end

local function animation_page()
  return {
    preview(),
    ui.section { "Motion", icon = "animation",
      switch_row { id = "animations", title = "Animations", icon = icons.motion,
                   subtitle = function(on) return on and "Things slide, grow and fade"
                                                    or "Everything jumps straight to its place" end,
                   on = animation_key("enabled"), set = animation_set("enabled") },
      choice_row { id = "speed", title = "Speed", info = "How fast every animation runs. Slow is twice as long, Faster half; the springs keep their shape.", icon = icons.speed,
                   options = { { "0.5", "Slow" }, { "1", "Normal" }, { "1.5", "Fast" }, { "2", "Faster" } },
                   value = function() return format(get("callia", "animation", "speed", 1)) end,
                   set = function(v) set("callia", "animation", "speed", v) end },
      choice_row { id = "springs", title = "Springiness", info = "Expressive springs overshoot a little and settle, as Material 3 Expressive's do; Calm ones are damped more, so they barely overshoot.", icon = icons.springs,
                   subtitle = function()
                     return get("callia", "animation", "springs", "expressive") == "standard"
                       and "Calm: things settle with barely a bounce"
                       or "Expressive: a little bounce as things land"
                   end,
                   options = { { "expressive", "Expressive" }, { "standard", "Calm" } },
                   value = function() return get("callia", "animation", "springs", "expressive") end,
                   set = function(v) set("callia", "animation", "springs", v) end },
      switch_row { id = "reduced", title = "Reduced motion", info = "For when motion is uncomfortable: no overshoot, and panels, menus and shapes fade in place instead of growing, morphing or rolling.", icon = icons.reduced,
                   subtitle = "No bounce; panels and shapes fade instead of growing and morphing",
                   on = function() return get("callia", "style", "reduced_motion", false) end,
                   set = function(on) set("callia", "style", "reduced_motion", tostring(on)) end },
    },
    ui.section { "What moves", icon = "motion_mode",
      ui.pair(
        switch_row { id = "opening", title = "Panels opening", icon = icons.opening,
                     subtitle = "The dashboard and menus grow out of what opened them",
                     on = animation_key("opening"), set = animation_set("opening") },
        switch_row { id = "travel", title = "Selections travelling", icon = icons.travel,
                     subtitle = "The highlight slides to what's chosen, stretching on the way",
                     on = animation_key("travel"), set = animation_set("travel") }
      ),
      ui.pair(
        switch_row { id = "morph", title = "Shapes morphing", icon = icons.morph,
                     subtitle = "Workspaces, buttons and badges change shape smoothly",
                     on = animation_key("morph"), set = animation_set("morph") },
        switch_row { id = "waves", title = "Waves and visualiser", icon = icons.waves,
                     subtitle = "Wavy progress, and bars dancing to the sound",
                     on = animation_key("waves"), set = animation_set("waves") }
      ),
      switch_row { id = "rolling", title = "Numbers rolling", icon = icons.rolling,
                   subtitle = "The clock's digits and levels roll as they change",
                   on = animation_key("rolling"), set = animation_set("rolling") },
    },
  }
end

-- Bar: callia.conf's [bar], which bar.lua reads, through lib/barlayout.lua.

local barlayout = require "barlayout"
local function bar_get(section, key, default) return get("callia", section, key, default) end
local function bar_look()
  if not reading then return barlayout.look(bar_get) end
  -- For the search's index: the field a row reads, not every [bar] key
  -- the look is made from.
  local saved = reading
  reading = nil
  local look = barlayout.look(bar_get)
  reading = saved
  return setmetatable({}, { __index = function(_, k)
    if reading then reading[#reading + 1] = "[bar] " .. k end
    return look[k]
  end })
end
local function bar_sections() return barlayout.sections(bar_get) end
local function bar_save(sections) set("callia", "bar", barlayout.lines(sections)) end
local section_titles = { start = "Start", centre = "Centre", ["end"] = "End" }

-- One section of the bar as rows, a capsule each: its modules, and
-- buttons to move it, join it with the next, split it, or take it out.
local function bar_section_rows(name)
  local sections = bar_sections()
  local list = sections[name]
  local side = (function() local e = bar_look().edge return e == "left" or e == "right" end)()
  local rows = {
    Row { padding = { 8, 12, 2, 12 }, gap = 8, align = "center",
          ui.text(section_titles[name], { size = 13, weight = "semibold", color = style.on_variant }),
          #list == 0 and ui.text("Empty", { size = 12, color = style.on_variant }) or false },
  }
  for i, capsule in ipairs(list) do
    local labels, first = {}, barlayout.module(capsule[1])
    for _, m in ipairs(capsule) do
      local known = barlayout.module(m)
      labels[#labels + 1] = known and known[2] or m
    end
    local key = name .. ":" .. table.concat(capsule, "+")
    local function button(icon, tip, f, enabled)
      if enabled == false then return Box { width = 36, height = 36 } end
      return ui.tooltip { tip, id = key .. ":" .. icon .. ":tip",
                          ui.icon_button { icon, id = key .. ":" .. icon, on_click = function() bar_save(f()) end } }
    end
    local at_start = name == "start" and i == 1
    local at_end = name == "end" and i == #list
    rows[#rows + 1] = ui.row {
      id = "bar_capsule:" .. key, title = table.concat(labels, ", "),
      leading = first and first[3] or "widgets",
      subtitle = #capsule > 1 and "One capsule" or nil,
      trailing = Row {
        gap = 0, align = "center",
        button(side and "arrow_upward" or "arrow_back", "Earlier", function() return barlayout.move(sections, name, i, -1) end, not at_start),
        button(side and "arrow_downward" or "arrow_forward", "Later", function() return barlayout.move(sections, name, i, 1) end, not at_end),
        button("link", "Into one capsule with the next", function() return barlayout.join(sections, name, i, 1) end, i < #list),
        button("link_off", "Each its own capsule", function() return barlayout.split(sections, name, i) end, #capsule > 1),
        button("close", "Take out of the bar", function()
          local s = sections
          for _, m in ipairs(capsule) do s = barlayout.remove(s, m) end
          return s
        end),
      },
    }
  end
  return Column { align = "stretch", gap = 0, rows }
end

-- The modules not in the bar, each with where to add it.
local function bar_missing_rows()
  local sections = bar_sections()
  local missing = barlayout.missing(sections)
  if #missing == 0 then return nil end
  local rows = {
    Row { padding = { 8, 12, 2, 12 },
          ui.text("Not in the bar", { size = 13, weight = "semibold", color = style.on_variant }) },
  }
  for _, m in ipairs(missing) do
    local function add(section)
      return ui.button { section_titles[section], id = "bar_add:" .. m[1] .. ":" .. section, size = "small",
                         icon = "add", on_click = function() bar_save(barlayout.place(sections, m[1], section)) end }
    end
    rows[#rows + 1] = ui.row {
      id = "bar_missing:" .. m[1], title = m[2], leading = m[3],
      trailing = Row { gap = 6, add("start"), add("centre"), add("end") },
    }
  end
  return Column { align = "stretch", gap = 0, rows }
end

-- Each bar module's click, right-click, wheel and hover card: callia.conf's
-- [bar] click_MODULE, right_MODULE, scroll_MODULE, hover_MODULE (bar.lua
-- has the defaults, the same as here). A module's row opens its sheet.
local module_rows
do
  local modules = {
    { "clock", "Clock", "schedule", panel = "the calendar", hover = true },
    { "bell", "Notifications", "notifications", panel = "the notifications", switch = "do not disturb" },
    { "bluetooth", "Bluetooth", "bluetooth", panel = "the Bluetooth menu", switch = "Bluetooth on or off" },
    { "network", "Network", "wifi", panel = "the Wi-Fi menu", switch = "Wi-Fi on or off", hover = true },
    { "volume", "Volume", "volume_up", panel = "the mixer", switch = "mute", scroll = "The wheel changes the volume",
      hover = true },
    { "battery", "Battery", "battery_full", hover = true },
    { "media", "What's playing", "music_note", panel = "the player", switch = "the next track", scroll = "The wheel skips tracks",
      hover = true },
    { "workspaces", "Workspaces", "space_dashboard", scroll = "The wheel steps through them", only_scroll = true },
  }
  local defaults = {
    click = { clock = "panel", bell = "panel", bluetooth = "dashboard", network = "dashboard", volume = "dashboard",
              battery = "dashboard", media = "panel" },
    right = { bell = "switch", bluetooth = "switch", network = "switch", volume = "switch", media = "switch" },
  }
  local function value(kind, id) return get("callia", "bar", kind .. "_" .. id, defaults[kind][id] or "none") end
  local words = { panel = "its panel", dashboard = "the dashboard", none = "nothing", switch = "a switch" }
  local open_module = state(nil)

  local function options(m, kind)
    local list = {}
    if kind == "right" and m.switch then list[#list + 1] = { "switch", "Switch" } end
    if m.panel then list[#list + 1] = { "panel", "Panel" } end
    list[#list + 1] = { "dashboard", "Dashboard" }
    list[#list + 1] = { "none", "None" }
    return list
  end

  local function summary(m)
    if m.only_scroll then
      return get("callia", "bar", "scroll_" .. m[1], true) and "Scrolling steps through them" or "Scrolling does nothing"
    end
    local click, right = value("click", m[1]), value("right", m[1])
    local text = "Click: " .. (click == "panel" and m.panel or words[click])
                 .. "; right-click: " .. (right == "switch" and m.switch or right == "panel" and m.panel or words[right])
    if m.hover and not get("callia", "bar", "hover_" .. m[1], get("callia", "bar", "hover_cards", true)) then
      text = text .. "; no card"
    end
    return text
  end

  sheets.module = function()
    local m
    for _, x in ipairs(modules) do if x[1] == open_module.value then m = x end end
    if not m then return { title = "Module" } end
    local id = m[1]
    local function heading(text) return ui.text(text, { size = 13, weight = "semibold", color = style.primary }) end
    -- The choices as radio rows, each saying what it does here.
    local function radios(list_id, kind)
      local now = value(kind, id)
      local rows = { gap = 0, align = "stretch", self = "stretch" }
      for _, o in ipairs(options(m, kind)) do
        local words_here = o[1] == "panel" and m.panel or o[1] == "switch" and m.switch
                           or o[1] == "dashboard" and "the dashboard, at this module" or "nothing"
        rows[#rows + 1] = Row {
          id = list_id .. ":" .. o[1], height = 40, gap = 4, align = "center", radius = style.round(20),
          cursor = "pointer", hovered = { background = style.hover(style.container_low, style.on_surface) },
          on_click = function() set("callia", "bar", kind .. "_" .. id, o[1]) end,
          ui.radio { id = list_id .. ":" .. o[1] .. ":radio", selected = now == o[1],
                     on_change = function() set("callia", "bar", kind .. "_" .. id, o[1]) end },
          ui.text(words_here:sub(1, 1):upper() .. words_here:sub(2), { size = 14, grow = 1,
                  weight = now == o[1] and "semibold" or nil }),
        }
      end
      return Column(rows)
    end
    return {
      title = m[2],
      subtitle = "On the bar",
      not m.only_scroll and Column { gap = 2, align = "stretch",
        heading("A click"),
        radios("module-click", "click") } or nil,
      not m.only_scroll and Column { gap = 2, align = "stretch",
        heading("A right-click"),
        radios("module-right", "right") } or nil,
      m.scroll and Row { gap = 12, align = "center",
        Column { grow = 1, gap = 2, align = "start", heading("Scrolling"),
                 ui.text(m.scroll, { size = 12, color = style.on_variant }) },
        ui.switch { id = "module-scroll", on = get("callia", "bar", "scroll_" .. id, true),
                    on_change = function(on) set("callia", "bar", "scroll_" .. id, tostring(on)) end } } or nil,
      m.hover and Row { gap = 12, align = "center",
        Column { grow = 1, gap = 2, align = "start", heading("Card on hover"),
                 ui.text(get("callia", "bar", "hover_cards", true) and "Resting on it opens a card of more"
                         or "Cards on hover are off for every module", { size = 12, color = style.on_variant, wrap = true }) },
        ui.switch { id = "module-hover", disabled = not get("callia", "bar", "hover_cards", true),
                    on = get("callia", "bar", "hover_" .. id, get("callia", "bar", "hover_cards", true)),
                    on_change = function(on) set("callia", "bar", "hover_" .. id, tostring(on)) end } } or nil,
    }
  end

  function module_rows()
    local rows = { gap = 2, align = "stretch" }
    for _, m in ipairs(modules) do
      rows[#rows + 1] = ui.row {
        id = "module:" .. m[1], title = m[2], leading = m[3], subtitle = summary(m),
        selected = picking.value == "module" and open_module.value == m[1],
        on_click = function()
          local again = picking.value == "module" and open_module.value == m[1]
          open_module.value = m[1]
          picking.value = not again and "module" or nil
        end,
        trailing = Icon { icons.chevron, size = 18, color = style.on_variant },
      }
    end
    return Column(rows)
  end
end

local function bar()
  return {
    ui.section { "Style", icon = "space_dashboard",
      choice_row { id = "bar_style", title = "Style", icon = icons.shape,
                   subtitle = function()
                     local v = bar_look().style
                     return v == "island" and "Each capsule apart, the wallpaper between them"
                       or v == "latch" and "Against the edge, its inner corners curving into the screen's sides"
                       or "One bar along the edge, a gap from it"
                   end,
                   options = { { "floating", "Floating" }, { "island", "Island" }, { "latch", "Latch" } },
                   value = function() return bar_look().style end,
                   set = function(v) set("callia", "bar", "style", v) end },
      choice_row { id = "bar_edge", title = "Edge", icon = icons.edge,
                   info = "In floating mode; tiling keeps the bar at the top.",
                   subtitle = function()
                     local e = bar_look().edge
                     return (e == "left" or e == "right") and "A column: the clock's hours over its minutes, the status as icons"
                       or "A row along the screen"
                   end,
                   options = { { "top", "Top" }, { "bottom", "Bottom" }, { "left", "Left" }, { "right", "Right" } },
                   value = function() return bar_look().edge end,
                   set = function(v) set("callia", "bar", "edge", v) end },
      choice_row { id = "bar_background", title = "Background", icon = icons.glass,
                   subtitle = function()
                     local b = bar_look().background
                     return b == "glass" and "Frosted over the wallpaper" or b == "none" and "Only the capsules"
                       or "Solid; a latched bar always is"
                   end,
                   options = { { "solid", "Solid" }, { "glass", "Glass" }, { "none", "None" } },
                   value = function() return bar_look().background end,
                   set = function(v) set("callia", "bar", "background", v) end },
      stepper_row { id = "bar_fillet", title = "Inward corners", icon = icons.corners, min = 4, max = 48, step = 2,
                        subtitle = "Latch",
                        format = function(v) return v .. " px" end,
                        value = function() return bar_look().fillet end,
                        set = function(v) set("callia", "bar", "fillet", v) end },
      switch_row { id = "bar_corners", title = "Screen corners", icon = icons.corners,
                       subtitle = function(on) return on and "Latch: all four rounded, the desktop framed" or "Latch: only along the bar" end,
                       on = function() return bar_look().corners end,
                       set = function(on) set("callia", "bar", "corners", tostring(on)) end },
    },
    ui.section { "Sizes", icon = "straighten",
      stepper_row { id = "bar_thickness", title = "Thickness", icon = icons.height, min = 24, max = 64, step = 2,
                      format = function(v) return v .. " px" end,
                      value = function() return bar_look().thickness end,
                      set = function(v) set("callia", "bar", { thickness = v, height = false }) end },
      stepper_row { id = "bar_icon_size", title = "Icon size", icon = icons.icon_size, min = 12, max = 28, step = 2,
                      format = function(v) return v .. " px" end,
                      value = function() return bar_look().icon_size end,
                      set = function(v) set("callia", "bar", "icon_size", v) end },
      stepper_row { id = "bar_gap", title = "Gap from the edge", icon = icons.gaps, min = 0, max = 32, step = 2,
                      subtitle = "Floating and island",
                      format = function(v) return v .. " px" end,
                      value = function() return bar_look().gap end,
                      set = function(v) set("callia", "bar", "gap", v) end },
      stepper_row { id = "bar_radius", title = "Corner radius", icon = icons.corners, min = 0, max = 32, step = 1,
                      subtitle = "Floating and island",
                      format = function(v) return v .. " px" end,
                      value = function() return math.floor(bar_look().radius) end,
                      set = function(v) set("callia", "bar", "radius", v) end },
      stepper_row { id = "bar_spacing", title = "Space between capsules", icon = icons.gaps, min = 0, max = 32, step = 2,
                    format = function(v) return v .. " px" end,
                    value = function() return bar_look().spacing end,
                    set = function(v) set("callia", "bar", "spacing", v) end },
    },
    ui.section { "Modules", icon = "widgets",
      function() return bar_section_rows("start") end,
      function() return bar_section_rows("centre") end,
      function() return bar_section_rows("end") end,
      bar_missing_rows,
      link_row { id = "bar_edit", title = "Arrange on the bar", icon = icons.edit,
                 subtitle = "Drag the modules between the sections and into capsules, right on the bar",
                 on_click = function() exec.run("callia msg bar edit") end },
    },
    ui.section { "Workspaces", icon = "space_dashboard",
      stepper_row { id = "workspaces_shown", title = "Workspaces shown", info = "Workspaces past this number appear in the bar only while a window is on them.", icon = icons.workspaces, min = 1, max = 10,
                    subtitle = "At least this many; ones past it show once something is on them",
                    value = function() return get("callia", "bar", "workspaces_shown", 5) end,
                    set = function(v) set("callia", "bar", "workspaces_shown", v) end },
      choice_row { id = "workspaces_style", title = "Look", icon = icons.numbers,
                   subtitle = "Shapes that morph, even dots, numbers, or numbered pills",
                   options = { { "expressive", "Shapes" }, { "dots", "Dots" }, { "numbers", "Numbers" }, { "pills", "Pills" } },
                   value = function()
                     return get("callia", "bar", "workspaces_style",
                                get("callia", "bar", "workspace_numbers", false) and "numbers" or "expressive")
                   end,
                   set = function(v) set("callia", "bar", "workspaces_style", v) end },
    },
    ui.section { "Behaviour", icon = "touch_app", id = "bar-behaviour",
      switch_row { id = "hover_cards", title = "Cards on hover", icon = "web_stories",
                   subtitle = function(on) return on and "Rest on a module for a card of more; each one's below"
                                                     or "Off: only a click opens anything" end,
                   on = function() return get("callia", "bar", "hover_cards", true) end,
                   set = function(on) set("callia", "bar", "hover_cards", tostring(on)) end },
      module_rows,
    },
    ui.section { "Colours", icon = "palette",
      choice_row { id = "bar_theme", title = "Theme", icon = "format_color_fill",
                   subtitle = "The bar's fill: the surface, or one of the scheme's containers (over the glass)",
                   options = { { "surface", "Surface" }, { "primary", "Primary" }, { "secondary", "Secondary" },
                               { "tertiary", "Tertiary" } },
                   value = function() return get("callia", "bar", "theme", "surface") end,
                   set = function(v) set("callia", "bar", "theme", v) end },
    },
    ui.section { "Clock", icon = "schedule",
      choice_row { id = "clock_style", title = "Clock's look", icon = "schedule",
                   options = { { "plain", "Plain" }, { "pill", "Pill" }, { "accent", "Accent" } },
                   value = function() return get("callia", "bar", "clock_style", "plain") end,
                   set = function(v) set("callia", "bar", "clock_style", v) end },
      choice_row { id = "hours", title = "Hours", icon = icons.clock, keys = "[clock] hours",
                   subtitle = function()
                     local twelve = require("timefmt").twelve()
                     local seconds = get("callia", "bar", "seconds", false)
                     return "Now " .. clock.format((twelve and "%-I:%M" or "%H:%M") .. (seconds and ":%S" or "")
                                                   .. (twelve and " %p" or ""))
                   end,
                   options = { { "24", "24-hour" }, { "12", "12-hour" } },
                   -- [clock] hours, as everywhere (Date and time sets it too).
                   value = function() return require("timefmt").twelve() and "12" or "24" end,
                   set = function(v) set("callia", "clock", "hours", v) end },
      switch_row { id = "seconds", title = "Seconds", icon = icons.seconds,
                   on = function() return get("callia", "bar", "seconds", false) end,
                   set = function(on) set("callia", "bar", "seconds", tostring(on)) end },
      switch_row { id = "date", title = "Date", icon = icons.date,
                   subtitle = function(on)
                     return on and ("Always beside the time: " .. clock.format("%a %-d %b")) or "On a click on the time"
                   end,
                   on = function() return get("callia", "bar", "date", false) end,
                   set = function(on) set("callia", "bar", "date", tostring(on)) end },
    },
    ui.section { "Now playing", icon = "music_note",
      choice_row { id = "media", title = "What's playing", icon = icons.media,
                   subtitle = function()
                     local m = get("callia", "bar", "media", "island")
                     return m == "island" and "A pill at the top that grows into the player when you rest on it"
                       or m == "bar" and "A chip in the bar; the player is in the dashboard"
                       or "Only in the dashboard"
                   end,
                   options = { { "island", "Island" }, { "bar", "In the bar" }, { "off", "Off" } },
                   value = function() return get("callia", "bar", "media", "island") end,
                   set = function(v) set("callia", "bar", "media", v) end },
    },
    ui.section { "Status", icon = "toggle_on",
      choice_row { id = "battery_style", title = "Battery's look", icon = "battery_horiz_075",
                   options = { { "icon", "Icon" }, { "pill", "Capsule" }, { "ring", "Ring" } },
                   value = function() return get("callia", "bar", "battery_style", "icon") end,
                   set = function(v) set("callia", "bar", "battery_style", v) end },
      ui.pair(
        switch_row { id = "volume_percent", title = "Volume percentage", icon = icons.sound,
                     subtitle = function(on) return on and "The level beside the speaker" or "The speaker alone" end,
                     on = function() return get("callia", "bar", "volume_percent", true) end,
                     set = function(on) set("callia", "bar", "volume_percent", tostring(on)) end },
        switch_row { id = "battery_percent", title = "Battery percentage", icon = icons.battery,
                     subtitle = function(on) return on and "The charge beside the battery" or "The battery alone" end,
                     on = function() return get("callia", "bar", "battery_percent", true) end,
                     set = function(on) set("callia", "bar", "battery_percent", tostring(on)) end }
      ),
    },
  }
end

-- The dock: callia.conf's [dock], with a picture of it as it is set.
local function dock_preview()
  return function()
    local edge = get("callia", "dock", "edge", "bottom")
    local shape = get("callia", "dock", "shape", "pill")
    local align = get("callia", "dock", "align", "center")
    local size = math.floor(get("callia", "dock", "icon_size", 36) * 0.6)
    local side = edge ~= "bottom"
    local icons_row = { gap = 6, align = "center", padding = 6, radius = style.round(size / 2 + 6),
                        background = style.container_high,
                        animate = { radius = style.quick } }
    local colours = { style.primary, style.secondary, style.tertiary, style.primary_container, style.secondary_container }
    for i = 1, 5 do
      icons_row[#icons_row + 1] = Box { id = "dock-preview:" .. i, width = size, height = size,
                                        radius = style.round(size * 0.3), background = colours[i],
                                        animate = { width = style.quick, height = style.quick } }
    end
    if shape == "full" then
      icons_row.radius = 0
      icons_row.self = "stretch"
      icons_row.justify = align == "start" and "start" or align == "end" and "end" or "center"
    end
    local dock = (side and Column or Row)(icons_row)
    local gap = shape == "full" and 0 or math.floor(get("callia", "dock", "gap", 8) * 0.6)
    local w, h = 320, 180
    return Row { justify = "center", self = "stretch", padding = { 4, 0, 8, 0 },
      -- A bottom dock in a Column (along: across; justify: down to the edge),
      -- a side one in a Row.
      (side and Row or Column) {
        id = "dock-preview", width = w, height = h, radius = style.round(16), clip = true,
        background = style.container_low, border = 1, border_color = style.outline,
        justify = edge == "left" and "start" or "end",
        align = shape == "full" and "stretch" or align == "start" and "start" or align == "end" and "end" or "center",
        padding = gap,
        dock,
      } }
  end
end

local function dock_page()
  local section = ui.section { "Dock", icon = "dock_to_bottom", dock_preview() }
  return {
    section,
    ui.section { "Showing and placing", icon = "dock_to_bottom",
      choice_row { id = "dock_show", title = "Show the dock", icon = icons.dock,
                   info = "In floating mode only: tiling keeps the bar alone.",
                   subtitle = function()
                     local v = get("callia", "dock", "show", "always")
                     return v == "covered" and "Slides away while a window is over it; touch the edge to bring it back"
                       or v == "auto" and "Hidden until the pointer touches its edge"
                       or "Always: windows keep clear of it"
                   end,
                   options = { { "always", "Always" }, { "covered", "Hide behind windows" }, { "auto", "Auto-hide" } },
                   value = function() return get("callia", "dock", "show", "always") end,
                   set = function(v) set("callia", "dock", "show", v) end },
      choice_row { id = "dock_edge", title = "Edge", icon = icons.edge,
                   options = { { "bottom", "Bottom" }, { "left", "Left" }, { "right", "Right" } },
                   value = function() return get("callia", "dock", "edge", "bottom") end,
                   set = function(v) set("callia", "dock", "edge", v) end },
      choice_row { id = "dock_shape", title = "Shape", icon = icons.shape,
                   subtitle = function()
                     return get("callia", "dock", "shape", "pill") == "full" and "Along the whole edge, its corners curving into the screen's sides"
                       or "A floating pill, as long as what's in it"
                   end,
                   options = { { "pill", "Pill" }, { "full", "Full width" } },
                   value = function() return get("callia", "dock", "shape", "pill") end,
                   set = function(v) set("callia", "dock", "shape", v) end },
      choice_row { id = "dock_align", title = "Position", icon = icons.align,
                   subtitle = "Where the pill sits along the edge, or where a full one's apps start",
                   options = { { "start", "Start" }, { "center", "Centre" }, { "end", "End" } },
                   value = function() return get("callia", "dock", "align", "center") end,
                   set = function(v) set("callia", "dock", "align", v) end },
      stepper_row { id = "dock_gap", title = "Gap from the edge", icon = icons.gaps, min = 0, max = 48, step = 2,
                    subtitle = "For the pill",
                    format = function(v) return v .. " px" end,
                    value = function() return get("callia", "dock", "gap", 8) end,
                    set = function(v) set("callia", "dock", "gap", v) end },
    },
    ui.section { "Icons", icon = "apps",
      stepper_row { id = "dock_icon_size", title = "Icon size", icon = icons.icon_size, min = 24, max = 64, step = 4,
                    format = function(v) return v .. " px" end,
                    value = function() return get("callia", "dock", "icon_size", 36) end,
                    set = function(v) set("callia", "dock", "icon_size", v) end },
      choice_row { id = "dock_magnify", title = "Magnification", icon = "zoom_in",
                   subtitle = "The icons under the pointer grow as a lens; not with window titles",
                   options = { { "1", "Off" }, { "1.3", "Small" }, { "1.5", "Medium" }, { "1.8", "Large" } },
                   value = function() return format(get("callia", "dock", "magnify", 1.5)) end,
                   set = function(v) set("callia", "dock", "magnify", v) end },
      choice_row { id = "dock_bounce", title = "Launching and attention", icon = "animation",
                   subtitle = "An app's icon while it starts, and when it wants you",
                   options = { { "hop", "Hop" }, { "wiggle", "Wiggle" }, { "off", "Off" } },
                   value = function() return get("callia", "dock", "bounce", "hop") end,
                   set = function(v) set("callia", "dock", "bounce", v) end },
      switch_row { id = "dock_previews", title = "Window previews", icon = "preview",
                   subtitle = function(on) return on and "Resting on a running app shows its windows" or "Only its name" end,
                   on = function() return get("callia", "dock", "previews", true) end,
                   set = function(on) set("callia", "dock", "previews", tostring(on)) end },
      ui.pair(
        choice_row { id = "dock_indicator", title = "Running apps", icon = icons.running,
                     subtitle = "A dot for each window, or one line",
                     options = { { "dots", "Dots" }, { "line", "Line" } },
                     value = function() return get("callia", "dock", "indicator", "dots") end,
                     set = function(v) set("callia", "dock", "indicator", v) end },
        switch_row { id = "dock_titles", title = "Window titles", icon = icons.titles,
                     subtitle = function(on)
                       return on and "Beside each running app's icon (a bottom dock)" or "Icons alone"
                     end,
                     on = function() return get("callia", "dock", "titles", false) end,
                     set = function(on) set("callia", "dock", "titles", tostring(on)) end }
      ),
      function()
        local n = select(2, tostring(get("callia", "dock", "pinned", "")):gsub("%S+", ""))
        return ui.row { id = "dock_pins", title = "Pinned apps", leading = icons.pin,
                        subtitle = (n == 0 and "None yet" or n == 1 and "One app" or (n .. " apps"))
                          .. ": right-click an app in the dock or the launcher, or drag one from the launcher onto the dock" }
      end,
    },
  }
end

-- Notifications: callia.conf's [notifications], and do not disturb.

local function notifications_page()
  return {
    ui.section { "Cards", icon = "stacks",
      switch_row { id = "dnd", title = "Do not disturb", icon = icons.dnd,
                   subtitle = function(on) return on and "Only critical ones show; the rest wait under the bell"
                                                    or "Cards show as they come" end,
                   on = function() return conf.value(conf.parse(watched.dnd.value), "", "dnd", false) end,
                   set = function(on) exec.run("callia msg history dnd " .. (on and "on" or "off")) end },
      choice_row { id = "timeout", title = "Cards stay", icon = icons.timer,
                   subtitle = "Low urgency ones for a little less; critical ones until dismissed",
                   options = { { "2", "2 s" }, { "4", "4 s" }, { "6", "6 s" }, { "10", "10 s" } },
                   value = function() return format(get("callia", "notifications", "timeout", 4)) end,
                   set = function(v) set("callia", "notifications", "timeout", v) end },
      choice_row { id = "visible", title = "At once", icon = icons.stack,
                   subtitle = "More wait for a place",
                   options = { { "2", "2" }, { "3", "3" }, { "4", "4" }, { "6", "6" } },
                   value = function() return get("callia", "notifications", "max_visible", 4) end,
                   set = function(v) set("callia", "notifications", "max_visible", v) end },
      choice_row { id = "history", title = "Notifications kept", icon = icons.history,
                   subtitle = "In the bell's panel; the oldest go first",
                   options = { { "50", "50" }, { "100", "100" }, { "200", "200" }, { "500", "500" } },
                   value = function() return get("callia", "notifications", "history", 100) end,
                   set = function(v) set("callia", "notifications", "history", v) end },
    },
    ui.section { "The bell's panel", icon = "history",
      link_row { id = "open-history", title = "Open the notifications", icon = icons.bell,
                 subtitle = "Also the bell in the bar",
                 on_click = function() exec.run("callia msg history show") end },
    },
  }
end

-- Wallpaper: wall's selection and wall.conf.

local modes = { { "fill", "Fill" }, { "fit", "Fit" }, { "center", "Center" }, { "stretch", "Stretch" } }

-- The selection file: WALL1, SET, the mode and the path, each ending in a NUL.
local function selection()
  local fields = {}
  for field in (watched.selection.value or ""):gmatch("([^%z]*)%z") do fields[#fields + 1] = field end
  if fields[1] ~= "WALL1" or fields[2] ~= "SET" then return nil end
  return { mode = fields[3], path = fields[4] }
end


-- The transition's preview: the chosen one (or another of the family each
-- time) played over and over while the page shows, from another wallpaper's
-- thumbnail into the current one's (whose subject map it has), at the
-- length chosen.
local wallpaper_showing = function() return false end -- Set once the pages exist.
local plays = state(0)
local playing = transitions.pick(get("callia", "wallpaper", "transition", "random"))
local function play_seconds() return transitions.seconds(playing, get("callia", "wallpaper", "length", "own")) end
local function play_next()
  if wallpaper_showing() then
    playing = transitions.pick(get("callia", "wallpaper", "transition", "random"), playing)
    plays.value = plays.value + 1
  end
  callia.after(play_seconds() + 1.3, play_next) -- Then a moment on the new one.
end
callia.after(0.5, play_next)

-- What the transition pane's options name while the pointer is over one.
local transition_hover = state(nil)

local function transition_preview(width)
  local n = plays.value
  local height = math.floor(width * 9 / 16)
  local new = wallpaper.path and wallpaper.thumbnail(wallpaper.path)
  local others = {}
  for _, w in ipairs(wallpaper.list()) do
    if w.path ~= wallpaper.path then others[#others + 1] = w end
  end
  local before = #others > 0 and wallpaper.thumbnail(others[n % #others + 1].path)
  local picture
  if new and before then
    picture = Image { new, id = "transition-preview:" .. n, fit = "cover", self = "stretch",
                      previous = before, map = wallpaper.map, transition = playing,
                      enter = { progress = 0 },
                      animate = { progress = ease { duration = play_seconds(), curve = "linear" } } }
  else
    picture = Box { self = "stretch", justify = "center", align = "center",
                    Icon { icons.image, size = 32, color = style.on_variant } }
  end
  local t = transitions.by_name[playing]
  return Box {
    width = width, height = height, radius = style.round(23), clip = true, background = style.container_high,
    picture,
    -- What's playing, as a pill on the picture's bottom left.
    t and Column { self = "stretch", padding = 10, justify = "end", align = "start",
      Row { height = 28, radius = style.round(14), padding = { 0, 12, 0, 10 }, gap = 6, align = "center",
            background = style.container_high,
            Icon { t.icon, size = 16, color = style.on_surface },
            ui.fade_text(t.label .. string.format(" · %.1f s", play_seconds()),
                         { id = "transition-preview:label", size = 12, weight = "semibold", color = style.on_surface }) },
    } or nil,
  }
end

-- A pill on a picture: opaque, one height along an edge.
local function pill(t)
  return Row {
    id = t.id, height = t.height or 40, radius = style.round((t.height or 40) / 2), gap = 8, align = "center",
    padding = { 0, t.text and 16 or 0, 0, t.text and (t.icon and 12 or 16) or 0 },
    width = not t.text and (t.height or 40) or nil, justify = not t.text and "center" or nil,
    background = t.background or style.container_high, cursor = t.on_click and "pointer" or nil,
    hovered = t.on_click and { background = style.hover(t.background or style.container_high, t.color or style.on_surface) } or nil,
    pressed = t.on_click and style.squeeze((t.height or 40) / 2) or nil,
    animate = { background = style.soft, scale = style.quick, radius = style.quick },
    on_click = t.on_click,
    t.leading or (t.icon and Icon { t.icon, size = 18, color = t.color or style.on_surface }) or nil,
    t.text and ui.text(t.text, { size = 14, weight = "semibold", color = t.color or style.on_surface,
                                 max_width = t.max_width, wrap = t.max_width and true or nil, max_lines = 1 }) or nil,
  }
end

local function open_picker() exec.run("callia msg wallpapers show") end
local function set_wallpaper(path, mode, quiet)
  local before = selection()
  exec.run("wall --set " .. quote(path) .. (mode and (" --mode " .. mode) or ""))
  if quiet or not before or not before.path then return end
  local undo = function() set_wallpaper(before.path, before.mode, true) end
  if before.path ~= path then
    toasts.show("Wallpaper: " .. (path:match("([^/]+)$") or path), { icon = icons.wallpaper, action = "Undo", on_action = undo })
  elseif mode and before.mode ~= mode then
    toasts.show("Fit: " .. mode, { icon = icons.wallpaper, action = "Undo", on_action = undo })
  end
end

-- The wallpaper's own picture, as large as the page allows: the thumbnail
-- when there is one, else the file.
local function picture_of(path, size)
  return path and (wallpaper.thumbnail(path, size) or path) or nil
end

-- The hero: the wallpaper itself, its name, its colours and Choose on it;
-- beside it (or under it, on a narrow page) the next few in the folder,
-- a click away.
local hero_hovered = state(false)
local function wallpaper_hero()
  local width = page_width()
  local current = selection()
  local path = current and current.path ~= "" and current.path or nil
  local wide = width >= 620
  local side = wide and math.floor(math.max(200, math.min(320, width * 0.3))) or width
  local main = wide and width - side - 12 or width
  local height = math.floor(math.max(220, math.min(460, main / 1.7)))

  local list, at = wallpaper.list(), 0
  for i, w in ipairs(list) do if w.path == path then at = i end end
  local next_ones = {}
  for k = 1, math.min(3, #list - (at > 0 and 1 or 0)) do
    next_ones[#next_ones + 1] = list[(at + k - 1) % #list + 1]
  end

  local scheme = { style.primary, style.secondary, style.tertiary, style.primary_container, style.tertiary_container }
  local dots = { id = "hero:colours", height = 32, radius = style.round(16), padding = { 0, 8 }, gap = 4,
                 align = "center", background = style.container_high }
  for i, colour in ipairs(scheme) do
    dots[#dots + 1] = Box { id = "hero:colour" .. i, width = 18, height = 18, shape = "circle", background = colour,
                            animate = { background = style.soft } }
  end
  local name = path and path:match("([^/]+)$") or "No wallpaper"
  local mode = current and current.mode
  local hero = Box {
    id = "hero", width = main, height = height, radius = style.round(32), clip = true,
    background = style.container, cursor = "pointer",
    on_click = open_picker, on_hover = function(inside) hero_hovered.value = inside end,
    path and Image { picture_of(path), id = "hero:picture:" .. path, self = "stretch", fit = "cover",
                     enter = { opacity = 0 }, animate = { opacity = style.soft } }
      or Box { self = "stretch", justify = "center", align = "center",
               Icon { icons.image, size = 48, color = style.on_variant } },
    -- A scrim while hovered: the whole picture is the button.
    Box { self = "stretch", background = callia.alpha(style.scrim, hero_hovered.value and 0.35 or 0),
          animate = { background = style.soft } },
    Column {
      self = "stretch", padding = 14, justify = "between",
      Row { align = "center", gap = 8,
            mode and pill { id = "hero:mode", height = 32, icon = icons.fit,
                            text = (mode:gsub("^%l", string.upper)) } or nil,
            Spacer {}, dots },
      Row { align = "center", gap = 8,
            pill { id = "hero:name", icon = icons.image, text = name, max_width = math.max(80, main - 250) },
            Spacer {},
            pill { id = "hero:choose", icon = icons.wallpaper, text = main >= 420 and "Choose" or nil,
                   background = style.primary, color = style.on_primary, on_click = open_picker } },
    },
  }

  local cards = { gap = 12, align = "stretch" }
  local n = #next_ones
  local card_w = wide and side or math.floor((width - 12 * (n - 1)) / math.max(n, 1))
  local card_h = wide and math.floor((height - 12 * (n - 1)) / math.max(n, 1)) or 120
  for i, w in ipairs(next_ones) do
    cards[#cards + 1] = Box {
      id = "hero:next:" .. w.path, width = card_w, height = card_h, radius = style.round(23), clip = true,
      background = style.container, cursor = "pointer",
      hovered = { scale = 1.02 }, pressed = { scale = 0.95 }, animate = { scale = style.quick },
      enter = { opacity = 0 },
      on_click = function() set_wallpaper(w.path, mode) end,
      Image { picture_of(w.path, "tile"), self = "stretch", fit = "cover", enter = { opacity = 0 },
              animate = { opacity = style.soft } },
      i == 1 and Column { self = "stretch", padding = 8, justify = "end", align = "start",
                          pill { height = 28, icon = "skip_next", text = "Next" } } or nil,
    }
  end
  if n == 0 then return hero end
  if wide then return Row { gap = 12, align = "start", hero, Column(cards) } end
  return Column { gap = 12, align = "start", hero, Row(cards) }
end

-- The main pane: how the next wallpaper comes in. The family as filter
-- chips, its transitions as a grid (another each time first), the
-- preview playing the chosen one, and the length.
local function transition_pane()
  local width = page_width()
  local value = get("callia", "wallpaper", "transition", "random")
  local family = transitions.family(value)
  local one = transitions.by_name[value]
  local length = tostring(get("callia", "wallpaper", "length", "own"))
  local lengths = {}
  for _, o in ipairs(transitions.lengths) do
    lengths[o[1]] = o[2]
    if tonumber(o[1]) and tonumber(o[1]) == tonumber(length) then length = o[1] end
  end

  local families = { { "random", "Any", "shuffle" }, { "subject", "Subject", "person" },
                     { "simple", "Simple", "gradient" }, { "sand", "Sand", "grain" } }
  local said
  local hovered = transition_hover.value
  if hovered and transitions.by_name[hovered] then
    local t = transitions.by_name[hovered]
    said = t.label .. ": " .. t.what
  elseif hovered == "family" then
    said = "Another " .. (family == "random" and "of any" or "of these") .. " each time"
  else
    local label = family == "random" and "Any, another each time"
      or (one and (one.label .. " · " .. family:gsub("^%l", string.upper)))
      or (family:gsub("^%l", string.upper) .. ", another each time")
    said = label .. " · " .. (lengths[length] or (length .. " s"))
  end

  local chips = { gap = 8, align = "center" }
  for _, f in ipairs(families) do
    chips[#chips + 1] = ui.chip { f[2], id = "transition:family:" .. f[1], selected = family == f[1],
                                  count = width >= 560 and transitions[f[1]] and #transitions[f[1]] or nil,
                                  on_click = function() set("callia", "wallpaper", "transition", f[1]) end }
  end

  -- The preview beside the grid when there's room, else above it.
  local inner = width - 40
  local beside = inner >= 640
  local preview_w = beside and math.floor(math.min(360, inner * 0.42)) or math.min(inner, 420)
  local grid_w = beside and inner - preview_w - 16 or inner

  local grid
  if family ~= "random" then
    local options = { { family, "Each time", "shuffle", "family" } }
    for _, t in ipairs(transitions[family]) do options[#options + 1] = { t[1], t[2], t[3], t[1] } end
    local gap = 8
    local cols, cell_w = ui.cells(#options, grid_w, 96, 150, gap)
    local cell_h = math.floor(math.max(64, math.min(80, cell_w * 0.6)))
    local cells = {}
    for _, o in ipairs(options) do
      local chosen = (o[1] == value)
      cells[#cells + 1] = Column {
        id = "transition:option:" .. o[1], width = cell_w, height = cell_h, radius = style.round(17),
        padding = { 10, 8 }, gap = 4, align = "center", justify = "center", cursor = "pointer",
        background = chosen and style.secondary_container or style.container_high,
        ring = chosen and 2.5 or 0,
        hovered = { background = style.hover(chosen and style.secondary_container or style.container_high,
                                             chosen and style.on_secondary_container or style.on_surface) },
        pressed = style.squeeze(17), animate = { background = style.soft, ring = style.soft, scale = style.quick, radius = style.quick },
        on_hover = function(inside)
          if inside then transition_hover.value = o[4]
          elseif transition_hover.value == o[4] then transition_hover.value = nil end
        end,
        on_click = function() set("callia", "wallpaper", "transition", o[1]) end,
        Icon { o[3], size = 22, fill = chosen and 1 or 0, animate = { fill = style.soft },
               color = chosen and style.on_secondary_container or style.on_surface },
        ui.text(o[2], { size = 12, weight = "semibold", max_width = cell_w - 16, wrap = true, max_lines = 1,
                        color = chosen and style.on_secondary_container or style.on_surface }),
      }
    end
    grid = grid_of(cells, cols, gap)
  else
    grid = Column { width = grid_w, gap = 6, padding = { 8, 4 },
      ui.text("Any of the " .. (#transitions.subject + #transitions.simple + #transitions.sand)
              .. " transitions, another each time.", { size = 14, color = style.on_surface, max_width = grid_w, wrap = true }),
      ui.text("Pick a family above to choose one, or to keep to one kind.",
              { size = 13, color = style.on_variant, max_width = grid_w, wrap = true }) }
  end

  local body = beside and Row { gap = 16, align = "start", grid, transition_preview(preview_w) }
    or Column { gap = 16, align = "center", transition_preview(preview_w), grid }

  return ui.pane {
    id = "transition-pane", width = page_width(), title = "Changing it", icon = icons.transition,
    shape = family == "random" and "cookie9" or family == "subject" and "flower"
      or family == "sand" and "soft_burst" or "clover4",
    subtitle = said,
    Row { gap = 8, align = "center", chips },
    body,
    (inner >= 520 and Row or Column) { align = inner >= 520 and "center" or "start", gap = 12,
          ui.text("Length", { size = 14, weight = "semibold", color = style.on_surface }),
          inner >= 520 and Spacer {} or nil,
          ui.segmented { id = "transition:length", value = length, options = transitions.lengths, small = true,
                         on_change = function(v) set("callia", "wallpaper", "length", v) end } },
  }
end

-- The picker's style: four cards, each saying how Super+W lays them out.
local picker_styles = {
  { "accordion", "Accordion", "view_week", "Each a strip, the chosen open in the middle" },
  { "wall", "Wall", "view_quilt", "Rows of tiles at their own shapes; for big folders" },
  { "depth", "Depth", "stacks", "A stack into the screen, the chosen in front" },
  { "sand", "Sand", "grain", "One large card, changing in sand" },
}
local function picker_pane()
  local width = page_width() - 40
  local chosen_style = get("callia", "wallpapers", "style", "accordion")
  local gap = 8
  local cols, cell_w = ui.cells(#picker_styles, width, 160, 340, gap)
  local cells = {}
  for _, p in ipairs(picker_styles) do
    local on = p[1] == chosen_style
    local ink = on and style.on_secondary_container or style.on_surface
    cells[#cells + 1] = Column {
      id = "picker:" .. p[1], width = cell_w, radius = style.round(23), padding = 16, gap = 10, cursor = "pointer",
      background = on and style.secondary_container or style.container_high, ring = on and 2.5 or 0,
      hovered = { background = style.hover(on and style.secondary_container or style.container_high, ink) },
      pressed = style.squeeze(23), animate = { background = style.soft, ring = style.soft, scale = style.quick, radius = style.quick },
      on_click = function() set("callia", "wallpapers", "style", p[1]) end,
      Box { width = 40, height = 40, shape = on and "cookie9" or "circle", justify = "center", align = "center",
            background = on and style.primary or style.container, animate = { shape = style.morph, background = style.soft },
            Icon { p[3], size = 20, color = on and style.on_primary or style.on_surface } },
      ui.text(p[2], { size = 16, weight = "bold", round = 100, color = ink }),
      ui.text(p[4], { size = 12, color = on and ink or style.on_variant, max_width = cell_w - 32, wrap = true, max_lines = 2 }),
    }
  end
  return ui.pane {
    id = "picker-pane", width = page_width(), title = "The picker", icon = "grid_view", shape = "clover4",
    subtitle = (function() for _, p in ipairs(picker_styles) do if p[1] == chosen_style then return p[2] .. " · Super+W" end end return "Super+W" end)(),
    grid_of(cells, cols, gap),
  }
end

local function wallpaper_page()
  return {
    wallpaper_hero,
    transition_pane,
    picker_pane,
    ui.section { "More", icon = "tune", id = "wallpaper-more", collapsible = true, open = false,
      summary = "Fit, background, folders",
      function()
        local current = selection()
        if not current or not current.path or current.path == "" then return nil end
        return ui.row {
          id = "mode", title = "Fit", leading = icons.fit,
          subtitle = "How it meets the screen",
          trailing = ui.segmented {
            id = "mode:choice", value = current.mode, options = modes,
            on_change = function(v) set_wallpaper(current.path, v) end,
          },
        }
      end,
      field_row { id = "background", title = "Background", icon = icons.colour, width = 120,
                  subtitle = "Around a fitted or centred one, as #353535",
                  value = function() return get("wall", "wallpaper", "background", "#353535") end, -- check: data
                  set = function(text)
                    if not text:match("^#%x%x%x%x%x%x$") then return end
                    set("wall", "wallpaper", "background", text)
                    exec.run("wall --reload")
                  end },
      field_row { id = "folders", title = "Folders", icon = icons.folder, width = 280,
                  subtitle = "Where the picker looks; commas between them",
                  value = function() return get("wall", "browser", "directories", "~/Pictures/Wallpapers") end,
                  set = function(text)
                    if not text:match("%S") then return end
                    set("wall", "browser", "directories", text)
                    exec.run("callia msg wallpapers rescan")
                  end },
      switch_row { id = "recursive", title = "Include subfolders", icon = icons.subfolders,
                   on = function() return get("wall", "browser", "recursive", true) end,
                   set = function(on)
                     set("wall", "browser", "recursive", tostring(on))
                     exec.run("callia msg wallpapers rescan")
                   end },
      function()
        local current = selection()
        return ui.row {
          id = "more-actions", title = "Draw it again", leading = icons.reset,
          subtitle = "Read the picture and its colours again",
          trailing = Row { gap = 8,
            ui.button { "Open its folder", kind = "text", size = "small", icon = icons.folder,
                        disabled = not (current and current.path and current.path ~= ""),
                        on_click = function()
                          exec.run("xdg-open " .. quote(current.path:match("^(.*)/[^/]*$") or current.path))
                        end },
            ui.button { "Draw again", kind = "tonal", size = "small",
                        on_click = function() exec.run("wall --reload") end } },
        }
      end,
    },
  }
end

-- Windows: livia.conf's [mode], [gaps] and [appearance], which livia
-- reads again on save.

local function livia_slider(t)
  t.file = "livia"
  t.step = 1
  t.value = function() return get("livia", t.section, t.key, t.default) end
  t.set = function(v) set("livia", t.section, t.key, math.floor(v + 0.5)) end
  t.describe = t.describe or function(v) return math.floor(v + 0.5) .. " px" end
  return slider_row(t)
end

-- The XCursor themes installed: folders with a cursors/ folder in the
-- places XCursor looks. Asked when the sheet opens.
local cursor_themes = state(nil)
local function find_cursor_themes()
  exec.run([[for d in "$HOME/.local/share/icons" "$HOME/.icons" /usr/share/icons; do
  for t in "$d"/*/; do [ -d "$t/cursors" ] && basename "$t"; done; done 2>/dev/null | sort -u]], function(out)
    local list = {}
    for name in (out or ""):gmatch("[^\n]+") do
      if name ~= "default" then list[#list + 1] = name end
    end
    cursor_themes.value = list
  end)
end

local function cursor_theme() return tostring(get("livia", "appearance", "cursor_theme", "default")) end

local function cursor_choice(name)
  local chosen = cursor_theme() == name
  return Row {
    height = 48, padding = { 0, 14 }, gap = 12, radius = style.round(24), cursor = "pointer",
    background = chosen and style.secondary_container or style.clear,
    hovered = { background = style.hover(chosen and style.secondary_container or style.container_high,
                                         chosen and style.on_secondary_container or style.on_surface) },
    animate = { background = style.soft },
    on_click = function()
      local before = cursor_theme()
      if before == name then return end
      set("livia", "appearance", "cursor_theme", name)
      toasts.show("Pointer: " .. (name == "default" and "the system's" or name),
                  { icon = "arrow_selector_tool", action = "Undo",
                    on_action = function() set("livia", "appearance", "cursor_theme", before) end })
    end,
    Icon { chosen and "check" or "arrow_selector_tool", size = 20,
           color = chosen and style.on_secondary_container or style.on_variant },
    ui.text(name == "default" and "The system's" or name,
            { size = 14, grow = 1, weight = chosen and "semibold" or nil,
              color = chosen and style.on_secondary_container or style.on_surface }),
  }
end

sheets.cursor = function()
  return {
    title = "Pointer",
    subtitle = cursor_theme() == "default" and "The system's" or cursor_theme(),
    function()
      local list = cursor_themes.value
      if not list then return ui.text("Looking…", { size = 13, color = style.on_variant }) end
      local rows = { gap = 2, align = "stretch", cursor_choice("default") }
      for _, name in ipairs(list) do rows[#rows + 1] = cursor_choice(name) end
      return Scroll { id = "cursor-themes", grow = 1, fade = style.edge_fade, Column(rows) }
    end,
    ui.text("More go in ~/.local/share/icons, a folder each with a cursors folder in it.",
            { size = 12, color = style.on_variant, wrap = true }),
  }
end

local function windows()
  return {
    ui.section { "New windows", icon = "select_window",
      choice_row { id = "mode", title = "Arranged", icon = "view_quilt",
                   subtitle = "How livia starts: windows where you put them, or tiled",
                   value = function() return get("livia", "mode", "default", "floating") end,
                   options = { { "floating", "Floating" }, { "tiling", "Tiled" } },
                   set = function(v) set("livia", "mode", "default", v) end },
      livia_slider { id = "title-bar", title = "Title bars", icon = "title", section = "appearance",
                     key = "title_bar_height", default = 32, low = 16, high = 96 },
    },
    ui.section { "Gaps", icon = "crop_free",
      livia_slider { id = "inner", title = "Between windows", icon = icons.inner, section = "gaps",
                     key = "inner", default = 8, low = 0, high = 32 },
      livia_slider { id = "outer", title = "Around them", icon = icons.outer, section = "gaps",
                     key = "outer", default = 8, low = 0, high = 32 },
      livia_slider { id = "border", title = "Borders", icon = icons.border, section = "appearance",
                     key = "border_width", default = 2, low = 0, high = 8,
                     describe = function(v)
                       v = math.floor(v + 0.5)
                       return v == 0 and "None" or v .. " px"
                     end },
    },
  }
end
local input_page
do

-- Input: livia.conf's [input], and the pointer from its [appearance].
-- livia applies them on save, the keymap too (a layout xkb doesn't know
-- keeps the one there was).

local function input_get(key, default) return get("livia", "input", key, default) end
local function input_set(key, value) set("livia", "input", key, tostring(value)) end

local function input_switch(t)
  t.on = function() return input_get(t.key, t.default) end
  t.set = function(on) input_set(t.key, on) end
  return switch_row(t)
end

local function input_choice(t)
  t.value = function() return input_get(t.key, t.default) end
  t.set = function(v) input_set(t.key, v) end
  return choice_row(t)
end

-- xkb's layouts and their variants, from its rules list, read when first
-- asked: { { "us", "English (US)" }, ... } and variants["us"] the same.
local xkb = nil
local function xkb_lists()
  if xkb then return xkb end
  xkb = { layouts = {}, variants = {}, names = {} }
  local file = io.open("/usr/share/X11/xkb/rules/base.lst", "r")
    or io.open("/usr/share/X11/xkb/rules/evdev.lst", "r")
  if not file then return xkb end
  local part
  for line in file:lines() do
    local heading = line:match("^! (%w+)")
    if heading then part = heading
    elseif part == "layout" then
      local code, name = line:match("^%s+(%S+)%s+(.-)%s*$")
      if code then xkb.layouts[#xkb.layouts + 1] = { code, name } xkb.names[code] = name end
    elseif part == "variant" then
      local code, of, name = line:match("^%s+(%S+)%s+([^:]+):%s*(.-)%s*$")
      if code then
        xkb.variants[of] = xkb.variants[of] or {}
        table.insert(xkb.variants[of], { code, name })
      end
    end
  end
  file:close()
  table.sort(xkb.layouts, function(a, b) return a[2]:lower() < b[2]:lower() end)
  return xkb
end

local function layouts_now()
  local list = {}
  for code in tostring(input_get("layout", "us")):gmatch("[^,%s]+") do list[#list + 1] = code end
  if #list == 0 then list[1] = "us" end
  return list
end
local function layout_words()
  local names = xkb_lists().names
  local words = {}
  for _, code in ipairs(layouts_now()) do words[#words + 1] = names[code] or code end
  return table.concat(words, ", ")
end

local layout_search = state("")
local function layout_choice(entry)
  local chosen = false
  for _, code in ipairs(layouts_now()) do if code == entry[1] then chosen = true end end
  return Row {
    height = 48, padding = { 0, 14 }, gap = 12, radius = style.round(24), cursor = "pointer",
    background = chosen and style.secondary_container or style.clear,
    hovered = { background = style.hover(chosen and style.secondary_container or style.container_high,
                                         chosen and style.on_secondary_container or style.on_surface) },
    animate = { background = style.soft },
    on_click = function()
      local before = input_get("layout", "us")
      if before == entry[1] then return end
      -- One layout chosen here; several are typed in the field, comma between.
      set("livia", "input", { { "layout", entry[1] }, { "variant", "" } })
      toasts.show("Keyboard: " .. entry[2], { icon = icons.keyboard, action = "Undo",
                  on_action = function() input_set("layout", before) end })
    end,
    Icon { chosen and "check" or icons.keyboard, size = 20,
           color = chosen and style.on_secondary_container or style.on_variant },
    ui.text(entry[2], { size = 14, grow = 1, weight = chosen and "semibold" or nil,
                        color = chosen and style.on_secondary_container or style.on_surface }),
    ui.text(entry[1], { size = 12, color = style.on_variant }),
  }
end

sheets.layout = function()
  return {
    title = "Keyboard layout",
    subtitle = layout_words(),
    ui.search { id = "layout-search", height = 44, placeholder = "Search layouts", focus = true,
                value = layout_search.value, background = style.container_high,
                on_change = function(text) layout_search.value = text end },
    function()
      local q = layout_search.value:lower()
      local list = {}
      for _, entry in ipairs(xkb_lists().layouts) do
        if q == "" or entry[2]:lower():find(q, 1, true) or entry[1]:lower():find(q, 1, true) then
          list[#list + 1] = entry
        end
      end
      if #list == 0 then
        return ui.empty { icon = icons.keyboard, title = "No layout is called that",
                          text = "xkb's layouts are listed, by name or by code" }
      end
      return Scroll { id = "layouts:" .. layout_search.value, grow = 1, fade = style.edge_fade, gap = 2, items = list,
                      row = layout_choice, key = function(e) return e[1] end, row_height = 48 }
    end,
    ui.text("Several layouts go in the field, a comma between them (us,de); a key in Options switches them.",
            { size = 12, color = style.on_variant, wrap = true }),
  }
end

local typing = state("")

function input_page()
  find_cursor_themes()
  return {
    ui.section { "Keyboard", icon = icons.keyboard,
      (function()
        index_add("Layout", "layout", "The keyboard's language: us, de, fr…", "[input] layout")
        return function()
          return ui.row {
            id = "layout", title = "Layout", leading = "language", selected = flashed("layout"),
            subtitle = "The keys' language",
            on_click = function()
              layout_search.value = ""
              picking.value = picking.value ~= "layout" and "layout" or nil
            end,
            trailing = Row { gap = 8, align = "center",
              ui.text(layout_words(), { size = 14, color = style.on_variant }),
              Icon { icons.chevron, size = 18, color = style.on_variant } },
          }
        end
      end)(),
      (function()
        index_add("Layout variant", "variant", "Dvorak, Colemak, international…")
        return function()
          local first = layouts_now()[1]
          local options = { { "", "Standard" } }
          for _, v in ipairs(xkb_lists().variants[first] or {}) do options[#options + 1] = v end
          local value = tostring(input_get("variant", ""))
          local shown = "Standard"
          for _, o in ipairs(options) do if o[1] == value then shown = o[2] end end
          return ui.row {
            id = "variant", title = "Variant", leading = "keyboard_alt", selected = flashed("variant"),
            subtitle = #options > 1 and ("Of " .. (xkb_lists().names[first] or first)) or "This layout has none",
            trailing = #options > 1 and Box { id = "variant:box",
              ui.button { shown, icon = icons.pick, id = "variant:button",
                          on_click = function() menu.value = menu.value ~= "variant" and "variant" or nil end },
              function()
                if menu.value ~= "variant" then return nil end
                local items = {}
                for _, o in ipairs(options) do
                  items[#items + 1] = Row {
                    id = "variant:" .. o[1], height = 40, padding = { 0, 14 }, radius = style.round(10),
                    cursor = "pointer", self = "stretch",
                    background = o[1] == value and style.secondary_container or style.clear,
                    hovered = { background = style.hover(style.container, style.on_surface) },
                    on_click = function() menu.value = nil input_set("variant", o[1]) end,
                    ui.text(o[2], { size = 14, color = o[1] == value and style.on_secondary_container or style.on_surface }),
                  }
                end
                return Popup {
                  place = "below", offset = 4, origin_x = 0.5, origin_y = 0,
                  on_close = function() menu.value = nil end,
                  min_width = 260, padding = 6, radius = style.round(16),
                  background = style.container, shadow = style.shadow,
                  Scroll { id = "variant:scroll", height = math.min(#items * 40, 360), fade = style.edge_fade,
                           Column { gap = 2, align = "stretch", table.unpack(items) } },
                }
              end,
            } or nil,
          }
        end
      end)(),
      field_row { id = "layouts", title = "Layouts, by code", icon = "translate", width = 180,
                  subtitle = "Several with a comma: us,de",
                  value = function() return tostring(input_get("layout", "us")) end,
                  set = function(text) if text:match("%S") then input_set("layout", text:gsub("%s", "")) end end },
      field_row { id = "xkb-options", title = "Options", icon = "tune", width = 220,
                  subtitle = "xkb's: ctrl:nocaps, grp:alt_shift_toggle…",
                  value = function() return tostring(input_get("options", "")) end,
                  placeholder = "None",
                  set = function(text) input_set("options", text:gsub("%s", "")) end },
      stepper_row { id = "repeat-delay", title = "Repeat after", icon = "hourglass_top",
                    subtitle = "A key held starts repeating", min = 150, max = 1000, step = 50,
                    format = function(v) return v .. " ms" end,
                    value = function() return input_get("repeat_delay", 600) end,
                    set = function(v) input_set("repeat_delay", v) end },
      stepper_row { id = "repeat-rate", title = "Repeat rate", icon = "repeat",
                    subtitle = "Characters a second, while held", min = 5, max = 80, step = 5,
                    format = function(v) return v .. " a second" end,
                    value = function() return input_get("repeat_rate", 25) end,
                    set = function(v) input_set("repeat_rate", v) end },
      function()
        return ui.row {
          id = "try-keys", title = "Try it", leading = "keyboard_keys",
          trailing = ui.field { id = "try-keys:field", width = math.min(260, math.max(120, page_width() - 250)),
                                value = typing.value, placeholder = "Type here",
                                on_change = function(text) typing.value = text end },
        }
      end,
    },
    ui.section { "Touchpad", icon = "touchpad_mouse",
      input_switch { id = "tap", key = "tap_to_click", default = true, title = "Tap to click", icon = "touch_app",
                     subtitle = "One finger left, two right, three middle" },
      input_switch { id = "tap-drag", key = "tap_and_drag", default = true, title = "Tap and drag", icon = "drag_pan",
                     subtitle = "Tap, then touch again and move" },
      input_switch { id = "drag-lock", key = "drag_lock", default = true, title = "Drag lock", icon = "lock",
                     subtitle = "Lifting a finger mid-drag doesn't drop it" },
      input_switch { id = "natural", key = "natural_scrolling", default = false, title = "Natural scrolling",
                     icon = "swap_vert", subtitle = "The page moves with your fingers" },
      input_switch { id = "dwt", key = "disable_while_typing", default = true, title = "Off while typing",
                     icon = "keyboard_hide", subtitle = "Palms on the touchpad don't move the pointer" },
      input_choice { id = "scroll-method", key = "scroll_method", default = "two_finger", title = "Scrolling",
                     icon = "swipe_vertical",
                     options = { { "two_finger", "Two fingers" }, { "edge", "Edge" }, { "button", "Button" }, { "none", "None" } } },
      input_choice { id = "click-method", key = "click_method", default = "button_areas", title = "Clicking",
                     icon = "ads_click", info = "Corners: the bottom right of the pad is a right click. Fingers: two fingers pressing are a right click, three a middle one.",
                     options = { { "button_areas", "Corners" }, { "clickfinger", "Fingers" }, { "none", "None" } } },
    },
    ui.section { "Mouse and pointer", icon = "mouse",
      slider_row { id = "pointer-speed", title = "Speed", icon = icons.speed, file = "livia",
                   low = -1, high = 1, step = 0.05,
                   value = function() return input_get("pointer_speed", 0) end,
                   set = function(v) input_set("pointer_speed", format(v)) end,
                   bubble = function(v) return (v > 0 and "+" or "") .. format(v) end,
                   describe = function(v)
                     return math.abs(v) < 0.025 and "As it comes" or v < 0 and "Slower" or "Faster"
                   end },
      input_choice { id = "accel", key = "accel", default = "adaptive", title = "Acceleration", icon = "trending_up",
                     subtitle = "Adaptive: quicker moves go further",
                     options = { { "adaptive", "Adaptive" }, { "flat", "Flat" } } },
      input_switch { id = "middle-emulation", key = "middle_button_emulation", default = false,
                     title = "Middle click from both buttons", icon = "mouse",
                     subtitle = "Left and right pressed together" },
      input_switch { id = "left-handed", key = "left_handed", default = false, title = "Left-handed",
                     icon = "front_hand", subtitle = "The buttons swapped" },
      (function()
        index_add("Cursor theme", "cursor-theme", "The pointer's look")
        return function()
          return ui.row {
            id = "cursor-theme", title = "Cursor theme", leading = "arrow_selector_tool",
            subtitle = "Apps started after the change take it too", selected = flashed("cursor-theme"),
            on_click = function()
              find_cursor_themes()
              picking.value = picking.value ~= "cursor" and "cursor" or nil
            end,
            trailing = Row { gap = 8, align = "center",
              ui.text(cursor_theme() == "default" and "The system's" or cursor_theme(),
                      { size = 14, color = style.on_variant }),
              Icon { icons.chevron, size = 18, color = style.on_variant } },
          }
        end
      end)(),
      choice_row { id = "cursor-size", title = "Cursor size", icon = "format_size",
                   value = function() return get("livia", "appearance", "cursor_size", 24) end,
                   options = { { "24", "24" }, { "32", "32" }, { "48", "48" }, { "64", "64" } },
                   set = function(v) set("livia", "appearance", "cursor_size", v) end },
    },
  }
end
end
-- Keys: livia.conf's [keys], listed and said in words as the cheatsheet
-- says them (lib/keys.lua). A binding opens in the side sheet: its
-- modifiers as chips, its key pressed or typed, and what it does. One
-- that's already bound says so, and saving takes it over.
local keys_page, keys_record
do
  local keys = require "keys"
  -- The binding in the sheet: { was = combo or nil, mods = {}, key, verb, arg }.
  local editing = state(nil)
  local recording = state(false)

  -- With Shift, xkb names the shifted symbol; livia.conf names the key.
  local unshifted = {
    exclam = "1", at = "2", numbersign = "3", dollar = "4", percent = "5", asciicircum = "6", ampersand = "7",
    asterisk = "8", parenleft = "9", parenright = "0", underscore = "minus", plus = "equal", question = "slash",
    colon = "semicolon", quotedbl = "apostrophe", less = "comma", greater = "period", braceleft = "bracketleft",
    braceright = "bracketright", bar = "backslash", asciitilde = "grave", iso_left_tab = "tab",
  }
  local modifier_keys = { shift_l = true, shift_r = true, control_l = true, control_r = true, alt_l = true,
                          alt_r = true, super_l = true, super_r = true, meta_l = true, meta_r = true,
                          iso_level3_shift = true, caps_lock = true }

  -- A key pressed while recording: true when it was taken.
  function keys_record(key, mods)
    if not recording.value or not editing.value then return false end
    local name = key:lower()
    if modifier_keys[name] then return true end
    if name == "escape" and not (mods.ctrl or mods.alt or mods.super or mods.shift) then
      recording.value = false
      return true
    end
    name = unshifted[name] or name
    local e = editing.value
    editing.value = { was = e.was, verb = e.verb, arg = e.arg, key = name,
                      mods = { mod = mods.super or nil, ctrl = mods.ctrl or nil, alt = mods.alt or nil,
                               shift = mods.shift or nil } }
    recording.value = false
    return true
  end

  local function action_of(e)
    local verb = e.verb or "spawn"
    local kind
    for _, v in ipairs(keys.verbs) do if v[1] == verb then kind = v[3] end end
    if not kind then return verb end
    local arg = tostring(e.arg or "")
    if arg == "" then
      arg = kind == "direction" and "left" or kind == "workspace" and "1" or kind == "step" and "+5" or ""
    end
    return verb .. " " .. arg
  end

  local function clash(e)
    if not e.key then return nil end
    local combo = keys.combo(e.mods, e.key)
    for _, b in ipairs(keys.list(watched.livia.value)) do
      if keys.same(b.combo, combo) and not (e.was and keys.same(b.combo, e.was)) then return b end
    end
  end

  local function edit_binding(b)
    if b then
      local mods, key = keys.parse(b.combo)
      local verb, arg = b.action:match("^(%S+)%s*(.*)$")
      editing.value = { was = b.combo, mods = mods, key = key, verb = verb, arg = arg }
    else
      editing.value = { mods = { mod = true }, verb = "spawn", arg = "" }
    end
    recording.value = not b
    picking.value = "binding"
  end

  local function save_binding()
    local e = editing.value
    if not e or not e.key then return end
    local action = action_of(e)
    if action:match("^spawn%s*$") then return end
    local combo = keys.combo(e.mods, e.key)
    local before = conf.read(paths.livia)
    local changes = {}
    local other = clash(e)
    if other then changes[#changes + 1] = { other.combo, false } end
    if e.was and e.was ~= combo then changes[#changes + 1] = { e.was, false } end
    changes[#changes + 1] = { combo, action }
    set("livia", "keys", changes)
    picking.value = nil
    editing.value = nil
    toasts.show(table.concat(keys.caps(combo), "+") .. ": " .. (keys.describe(action)),
                { icon = icons.keyboard, action = "Undo", on_action = function() conf.restore(paths.livia, before) end })
  end

  local function delete_binding()
    local e = editing.value
    if not e or not e.was then return end
    local before = conf.read(paths.livia)
    set("livia", "keys", e.was, nil)
    picking.value = nil
    editing.value = nil
    toasts.show("Binding removed", { icon = "delete", action = "Undo",
                                     on_action = function() conf.restore(paths.livia, before) end })
  end

  local function keycaps(caps, color)
    local row = { gap = 4, align = "center" }
    for i, c in ipairs(caps) do
      if i > 1 then row[#row + 1] = ui.text("+", { size = 11, color = style.on_variant }) end
      row[#row + 1] = Box { height = 26, min_width = 26, padding = { 0, 8 }, radius = style.round(8),
                            justify = "center", align = "center", background = style.container_high,
                            ui.text(c, { size = 12, weight = "semibold", color = color or style.on_surface }) }
    end
    return Row(row)
  end

  sheets.binding = function()
    local e = editing.value
    if not e then return { title = "Binding" } end
    local verb_kind
    for _, v in ipairs(keys.verbs) do if v[1] == e.verb then verb_kind = v[3] end end
    local function change(field, value)
      local n = { was = e.was, mods = e.mods, key = e.key, verb = e.verb, arg = e.arg }
      n[field] = value
      editing.value = n
    end
    local mod_chips = { gap = 6 }
    for _, m in ipairs(keys.modifiers) do
      mod_chips[#mod_chips + 1] = ui.chip { keys.cap(m), id = "binding-mod:" .. m, selected = e.mods[m] == true,
        on_click = function()
          local mods = {}
          for k, v in pairs(e.mods) do mods[k] = v end
          mods[m] = not mods[m] or nil
          change("mods", mods)
        end }
    end
    local verb_options = {}
    for _, v in ipairs(keys.verbs) do verb_options[#verb_options + 1] = { v[1], v[2] } end
    local verb_words = e.verb
    for _, v in ipairs(keys.verbs) do if v[1] == e.verb then verb_words = v[2] end end
    local argument
    if verb_kind == "command" then
      argument = ui.field { id = "binding-command", width = sheet_width() - 36, value = e.arg or "",
                            placeholder = "A command, as in a terminal", on_change = function(t) change("arg", t) end }
    elseif verb_kind == "direction" then
      argument = ui.segmented { id = "binding-direction", value = e.arg ~= "" and e.arg or "left",
        options = { { "left", "←" }, { "down", "↓" }, { "up", "↑" }, { "right", "→" } },
        on_change = function(v) change("arg", v) end }
    elseif verb_kind == "workspace" then
      argument = ui.stepper { id = "binding-workspace", value = tonumber(e.arg) or 1, min = 1, max = 9,
                              on_change = function(v) change("arg", tostring(v)) end }
    elseif verb_kind == "step" then
      argument = ui.segmented { id = "binding-step", value = e.arg ~= "" and e.arg or "+5",
        options = e.verb == "gaps" and { { "+2", "Wider" }, { "-2", "Narrower" } } or { { "+5", "Up" }, { "-5", "Down" } },
        on_change = function(v) change("arg", v) end }
    end
    local other = clash(e)
    local combo_caps = e.key and keys.caps(keys.combo(e.mods, e.key)) or nil
    local ready = e.key and not action_of(e):match("^spawn%s*$")
    return {
      title = e.was and "Change the binding" or "A new binding",
      subtitle = e.was and table.concat(keys.caps(e.was), " + ") or "",
      ui.text("Keys", { size = 13, weight = "semibold", color = style.primary }),
      Row(mod_chips),
      Row {
        id = "binding-record", height = 56, padding = { 0, 16 }, gap = 12, align = "center", radius = style.round(16),
        cursor = "pointer", self = "stretch",
        background = recording.value and style.primary_container or style.container_high,
        animate = { background = style.soft },
        on_click = function() recording.value = not recording.value end,
        Icon { recording.value and "radio_button_checked" or "keyboard", size = 20,
               color = recording.value and style.on_primary_container or style.on_variant },
        recording.value and ui.text("Press the keys", { size = 14, grow = 1, color = style.on_primary_container })
          or (combo_caps and Row { grow = 1, keycaps(combo_caps) }
              or ui.text("Click, then press the keys", { size = 14, grow = 1, color = style.on_variant })),
      },
      ui.field { id = "binding-key", width = sheet_width() - 36, value = e.key or "",
                 placeholder = "Or type the key's name: q, return, xf86audiomute",
                 on_change = function(t) change("key", t:lower():gsub("%s", "") ~= "" and t:lower():gsub("%s", "") or nil) end },
      ui.text("A Super binding that's already taken goes to livia first: change its modifiers here instead.",
              { size = 12, color = style.on_variant, wrap = true }),
      ui.text("Does", { size = 13, weight = "semibold", color = style.primary }),
      Row { menu_button("binding-verb", e.verb, verb_options, function(v) change("verb", v) change("arg", "") end, verb_words) },
      argument,
      other and Row { gap = 8, align = "center", padding = { 8, 12 }, radius = style.round(12),
                      background = style.tertiary_container,
        Icon { icons.warning, size = 18, color = style.on_tertiary_container },
        ui.text(table.concat(combo_caps, "+") .. " is taken: " .. other.text .. ". Saving takes it over.",
                { size = 12, grow = 1, wrap = true, color = style.on_tertiary_container }) } or nil,
      Spacer {},
      Row { gap = 8, align = "center",
        e.was and ui.button { "Remove", kind = "text", icon = "delete", on_click = delete_binding } or nil,
        Spacer {},
        ui.button { "Cancel", kind = "text", on_click = function() picking.value = nil editing.value = nil end },
        ui.button { "Save", kind = "filled", disabled = not ready, on_click = save_binding } },
    }
  end

  function keys_page()
    index_add("Key bindings", "keys-add", "Shortcuts: what each key does")
    index_add("Add a binding", "keys-add", "A new shortcut")
    return {
      plain_section { "Shortcuts", icon = "keyboard_command_key",
        ui.row { id = "keys-add", title = "Add a binding", leading = "add",
                 subtitle = "Super + / shows them all, anywhere",
                 on_click = function() edit_binding(nil) end,
                 trailing = Icon { icons.chevron, size = 18, color = style.on_variant } } },
      function()
        local by_group = {}
        for _, b in ipairs(keys.list(watched.livia.value)) do
          by_group[b.group] = by_group[b.group] or {}
          table.insert(by_group[b.group], b)
        end
        local column = { gap = 22, align = "stretch" }
        for _, g in ipairs(keys.groups) do
          local list = by_group[g[1]]
          if list then
            local section = { g[2], icon = g[3], id = "keys:" .. g[1] }
            for _, b in ipairs(list) do
              local editing_this = editing.value and editing.value.was == b.combo
              section[#section + 1] = ui.row {
                id = "key:" .. b.combo, title = b.text, selected = editing_this,
                subtitle = b.action:match("^spawn ") and b.text ~= b.action:gsub("^spawn ", "") and b.action:gsub("^spawn ", "") or nil,
                on_click = function() edit_binding(b) end,
                trailing = keycaps(b.caps),
              }
            end
            column[#column + 1] = plain_section(section)
          end
        end
        return Column(column)
      end,
    }
  end
end

-- Window rules: livia.conf's [rule] blocks, in order (a later rule's
-- settings win over an earlier one's). Each opens in the side sheet;
-- `CALLIA_SETTINGS_RULE=APP_ID callia app settings` (the dock's "Rule for
-- this app") opens a new one for that app.
local rules_page
do
  local rule_order = { "app_id", "title", "floating", "always_on_top", "sticky", "title_bar", "tag", "monitor",
                       "size", "position" }
  -- The rule in the sheet: { index = its place or nil, values = { key = "value" } }.
  local rule_editing = state(nil)

  local function rules() return conf.blocks(watched.livia.value, "rule") end

  local function rule_name(r)
    if r.app_id and r.title then return r.app_id .. " · “" .. r.title .. "”" end
    return r.app_id or (r.title and ("“" .. r.title .. "”")) or "Every window"
  end

  local function rule_summary(r)
    local parts = {}
    if r.floating == "true" then parts[#parts + 1] = "floats" end
    if r.always_on_top == "true" then parts[#parts + 1] = "on top" end
    if r.sticky == "true" then parts[#parts + 1] = "on every workspace" end
    if r.title_bar == "false" then parts[#parts + 1] = "no title bar" end
    if r.tag then parts[#parts + 1] = "workspace " .. r.tag end
    if r.monitor then parts[#parts + 1] = "on " .. r.monitor end
    if r.size then parts[#parts + 1] = r.size:gsub("x", " × ") end
    if r.position then parts[#parts + 1] = r.position == "center" and "centred" or ("at " .. r.position) end
    if #parts == 0 then return "Nothing set yet" end
    local text = table.concat(parts, ", ")
    return text:sub(1, 1):upper() .. text:sub(2)
  end

  local function rules_save(list, before, message)
    conf.set_blocks(paths.livia, "rule", list, { before = "keys", order = rule_order })
    toasts.show(message, { icon = "rule", action = "Undo", on_action = function() conf.restore(paths.livia, before) end })
  end

  local function rule_open(index, values)
    local copy = {}
    for k, v in pairs(values or {}) do copy[k] = v end
    rule_editing.value = { index = index, values = copy }
    picking.value = "rule"
  end

  local function rule_set(key, value)
    local e = rule_editing.value
    if not e then return end
    local values = {}
    for k, v in pairs(e.values) do values[k] = v end
    values[key] = value ~= "" and value or nil
    rule_editing.value = { index = e.index, values = values }
  end

  local function rule_switch(id, title, key, on_default, icon)
    local e = rule_editing.value
    local value = e.values[key]
    local on = value == nil and on_default or value == "true"
    return Row { gap = 12, align = "center", height = 44,
      Icon { icon, size = 20, color = style.on_variant },
      ui.text(title, { size = 14, grow = 1 }),
      ui.switch { id = "rule-" .. id, on = on, on_change = function(v)
        rule_set(key, v == on_default and "" or tostring(v))
      end } }
  end

  sheets.rule = function()
    local e = rule_editing.value
    if not e then return { title = "Rule" } end
    local v = e.values
    local width = sheet_width() - 36
    -- The windows open now, as chips to match one.
    local seen, chips = {}, {}
    for _, w in ipairs(compositor.windows() or {}) do
      if w.app_id and w.app_id ~= "" and not seen[w.app_id] and #chips < 6 then
        seen[w.app_id] = true
        chips[#chips + 1] = ui.chip { w.app_id, id = "rule-app:" .. w.app_id, selected = v.app_id == w.app_id,
                                      on_click = function() rule_set("app_id", w.app_id) end }
      end
    end
    local monitors = { { "", "Any" } }
    for _, d in ipairs(compositor.displays() or {}) do monitors[#monitors + 1] = { d.name, d.name } end
    local size_w, size_h = (v.size or ""):match("^(%d+)x(%d+)$")
    local ready = (v.app_id or v.title) ~= nil
    return {
      title = e.index and "Change the rule" or "A new rule",
      subtitle = rule_name(v),
      ui.text("Windows it's for", { size = 13, weight = "semibold", color = style.primary }),
      ui.field { id = "rule-app-id", width = width, label = "App id (an X11 window's class)", value = v.app_id or "",
                 placeholder = "* is anything, ? one character", on_change = function(t) rule_set("app_id", t) end },
      #chips > 0 and grid_of(chips, 2, 6) or nil,
      ui.field { id = "rule-title", width = width, label = "Title", value = v.title or "",
                 placeholder = "Any", on_change = function(t) rule_set("title", t) end },
      ui.text("What they get", { size = 13, weight = "semibold", color = style.primary }),
      Scroll { id = "rule-scroll", grow = 1, fade = style.edge_fade, Column { gap = 4, align = "stretch",
        rule_switch("floating", "Float over the tiles", "floating", false, "picture_in_picture"),
        rule_switch("top", "Always on top", "always_on_top", false, "vertical_align_top"),
        rule_switch("sticky", "On every workspace", "sticky", false, "push_pin"),
        rule_switch("title-bar", "livia's title bar", "title_bar", true, "title"),
        Row { gap = 12, align = "center", height = 44,
          Icon { icons.workspaces, size = 20, color = style.on_variant },
          ui.text("Workspace", { size = 14, grow = 1 }),
          ui.stepper { id = "rule-tag", value = tonumber(v.tag) or 0, min = 0, max = 9,
                       format = function(n) return n == 0 and "Any" or tostring(n) end,
                       on_change = function(n) rule_set("tag", n == 0 and "" or tostring(n)) end } },
        #monitors > 2 and Row { gap = 12, align = "center", height = 44,
          Icon { "monitor", size = 20, color = style.on_variant },
          ui.text("Opens on", { size = 14, grow = 1 }),
          menu_button("rule-monitor", v.monitor or "", monitors, function(m) rule_set("monitor", m) end,
                      v.monitor or "Any") } or nil,
        Row { gap = 8, align = "center", height = 52,
          Icon { "aspect_ratio", size = 20, color = style.on_variant },
          ui.text("Size", { size = 14, grow = 1 }),
          ui.field { id = "rule-width", width = 76, value = size_w or "", placeholder = "Width",
                     on_change = function(t)
                       t = t:gsub("%D", "")
                       rule_set("size", t ~= "" and (t .. "x" .. (size_h or "600")) or "")
                     end },
          ui.text("×", { size = 14, color = style.on_variant }),
          ui.field { id = "rule-height", width = 76, value = size_h or "", placeholder = "Height",
                     on_change = function(t)
                       t = t:gsub("%D", "")
                       rule_set("size", t ~= "" and ((size_w or "800") .. "x" .. t) or "")
                     end } },
        Row { gap = 12, align = "center", height = 44,
          Icon { "center_focus_strong", size = 20, color = style.on_variant },
          ui.text("Centred", { size = 14, grow = 1 }),
          ui.switch { id = "rule-centre", on = v.position == "center",
                      on_change = function(on) rule_set("position", on and "center" or "") end } },
      } },
      Row { gap = 8, align = "center",
        e.index and ui.button { "Remove", kind = "text", icon = "delete", on_click = function()
          local before = conf.read(paths.livia)
          local list = rules()
          table.remove(list, e.index)
          picking.value = nil
          rule_editing.value = nil
          rules_save(list, before, "Rule removed")
        end } or nil,
        Spacer {},
        ui.button { "Cancel", kind = "text", on_click = function() picking.value = nil rule_editing.value = nil end },
        ui.button { "Save", kind = "filled", disabled = not ready, on_click = function()
          local before = conf.read(paths.livia)
          local list = rules()
          if e.index and list[e.index] then list[e.index] = v else list[#list + 1] = v end
          picking.value = nil
          rule_editing.value = nil
          rules_save(list, before, "Rule for " .. rule_name(v) .. " saved")
        end } },
    }
  end

  -- Asked for by the dock: a new rule for this app.
  local asked_rule = os.getenv("CALLIA_SETTINGS_RULE")
  if asked_rule and asked_rule ~= "" then
    local existing
    for i, r in ipairs(rules()) do if r.app_id == asked_rule and not r.title then existing = i end end
    if existing then rule_open(existing, rules()[existing]) else rule_open(nil, { app_id = asked_rule }) end
  end

  function rules_page()
    index_add("Window rules", "rules-add", "Windows that float, open on a workspace, at a size")
    index_add("Add a rule", "rules-add", "For an app, or windows with a title")
    return {
      plain_section { "Rules", icon = "rule",
        ui.row { id = "rules-add", title = "Add a rule", leading = "add",
                 subtitle = "Or right-click an app in the dock: Rule for this app",
                 on_click = function() rule_open(nil, {}) end,
                 trailing = Icon { icons.chevron, size = 18, color = style.on_variant } } },
      function()
        local list = rules()
        if #list == 0 then
          return ui.empty { icon = "rule", title = "No rules", text = "Every window opens as livia places it" }
        end
        local section = { "Windows", icon = "select_window", id = "rules-list" }
        for i, r in ipairs(list) do
          local open_now = rule_editing.value and rule_editing.value.index == i
          section[#section + 1] = ui.row {
            id = "rule:" .. i, title = rule_name(r), subtitle = rule_summary(r), leading = "rule",
            selected = open_now, on_click = function() rule_open(i, r) end,
            trailing = Icon { icons.chevron, size = 18, color = style.on_variant },
          }
        end
        section[#section + 1] = ui.row { id = "rules-order", title = "When two rules match a window",
                                         leading = "info", subtitle = "The one further down wins" }
        return plain_section(section)
      end,
    }
  end
end

-- Sound: the outputs and microphones (the default chosen, each one's level),
-- what apps play (their level and where), and the cards' profiles; from
-- callia's audio service (PipeWire through Pulse), applied at once. The
-- mixer panel has the same, from the bar.
local sound_page
do
  local kind_icons = { speaker = "speaker", headphones = "headphones", headset = "headset_mic", hdmi = "tv",
                       bluetooth = "bluetooth", usb = "usb", microphone = "mic" }

  local function level_slider(id, kind, device)
    return ui.slider { id = id, width = 180, value = math.min(1, device.volume or 0),
                       bubble = function(f) return math.floor(f * 100 + 0.5) .. "%" end,
                       on_change = function(f) audio.set_level(kind, device.id, f) end }
  end

  local function device_rows(kind, list)
    local rows = {}
    for _, d in ipairs(list) do
      rows[#rows + 1] = ui.row {
        id = kind .. ":" .. d.id, title = d.name or "Device", leading = kind_icons[d.kind] or "speaker",
        subtitle = d.default and ((d.muted and "Muted" or percent(d.volume or 0)) .. ", in use")
                   or "Click to use it",
        selected = d.default,
        on_click = not d.default and function() audio.set_default(kind, d.id) end or nil,
        trailing = Row { gap = 8, align = "center",
          ui.icon_button { d.muted and (kind == "input" and "mic_off" or "volume_off") or (kind == "input" and "mic" or "volume_up"),
                           id = kind .. ":" .. d.id .. ":mute", selected = d.muted,
                           on_click = function() audio.set_mute(kind, d.id) end },
          level_slider(kind .. ":" .. d.id .. ":level", kind, d) },
      }
    end
    if #rows == 0 then
      rows[1] = ui.row { id = kind .. ":none", title = kind == "input" and "No microphone" or "No output",
                         leading = "do_not_disturb_on" }
    end
    return rows
  end

  local function section(title, icon, id, rows)
    local t = { title, icon = icon, id = id }
    for _, r in ipairs(rows) do t[#t + 1] = r end
    return plain_section(t)
  end

  function sound_page()
    index_add("Output", "sound-outputs", "Speakers, headphones: which one plays")
    index_add("Microphone", "sound-inputs", "Which one listens")
    index_add("App volumes", "sound-apps", "Each app's level and output")
    index_add("Sound card profiles", "sound-cards", "Stereo, surround, HDMI")
    return {
      function() return section("Output", "volume_up", "sound-outputs", device_rows("output", audio.outputs() or {})) end,
      function() return section("Microphone", "mic", "sound-inputs", device_rows("input", audio.inputs() or {})) end,
      function()
        local rows = {}
        local outputs = audio.outputs() or {}
        for _, st in ipairs(audio.streams() or {}) do
          local options = {}
          local where = "—"
          for _, o in ipairs(outputs) do
            options[#options + 1] = { tostring(o.id), o.name or "Output" }
            if o.id == st.output then where = o.name or "Output" end
          end
          rows[#rows + 1] = ui.row {
            id = "stream:" .. st.id, title = st.app or "An app", leading = "music_note",
            subtitle = st.title,
            trailing = Row { gap = 8, align = "center",
              #outputs > 1 and menu_button("stream:" .. st.id .. ":to", tostring(st.output), options,
                                           function(v) audio.move_stream(st.id, tonumber(v) or v) end, where) or nil,
              st.adjustable ~= false and level_slider("stream:" .. st.id .. ":level", "stream", st) or nil },
          }
        end
        if #rows == 0 then
          rows[1] = ui.row { id = "streams:none", title = "Nothing is playing", leading = "music_off",
                             subtitle = "Apps playing sound show here, each with its own level" }
        end
        return section("Apps", "apps", "sound-apps", rows)
      end,
      function()
        local rows = {}
        for _, card in ipairs(audio.cards() or {}) do
          local options, shown = {}, card.profile
          for _, pr in ipairs(card.profiles or {}) do
            if pr.available ~= false then options[#options + 1] = { pr.name, pr.label or pr.name } end
            if pr.name == card.profile then shown = pr.label or pr.name end
          end
          rows[#rows + 1] = ui.row {
            id = "card:" .. card.id, title = card.name or "Sound card", leading = "graphic_eq",
            trailing = #options > 1 and menu_button("card:" .. card.id .. ":profile", card.profile or "", options,
                                                    function(v) audio.set_profile(card.id, v) end, shown) or nil,
          }
        end
        if #rows == 0 then return nil end
        return section("Cards", "graphic_eq", "sound-cards", rows)
      end,
      plain_section { "More", icon = "tune",
        link_row { id = "open-mixer", title = "The mixer", icon = icons.sound,
                   subtitle = "The same, as a panel from the bar",
                   on_click = function() exec.run("callia msg mixer show") end } },
    }
  end
end

-- Date and time: the time zone and network time (timedatectl, which asks
-- for the password through polkit), and how times and weeks are shown
-- everywhere: callia.conf's [clock] hours and week_start (lib/timefmt.lua),
-- which the bar, the calendar panel, cal, the dashboard and the
-- notifications all read.
local date_page
do
  local timefmt = require "timefmt"
  local zone = state(nil)       -- The time zone now.
  local ntp = state(nil)        -- Whether the clock follows network time.
  local zones = state(nil)      -- Every zone, asked when the sheet first opens.
  local zone_search = state("")
  local busy = state(nil)

  local function ask()
    exec.run("timedatectl show -p Timezone --value 2>/dev/null || readlink /etc/localtime | sed 's|.*zoneinfo/||'",
             function(out) zone.value = (out or ""):match("^%s*(%S+)") or "" end)
    exec.run("timedatectl show -p NTP --value 2>/dev/null", function(out) ntp.value = (out or ""):match("yes") ~= nil end)
  end

  local function set_zone(name)
    local before = zone.value
    busy.value = "zone"
    exec.run("timedatectl set-timezone " .. quote(name) .. " 2>&1", function(out, status)
      busy.value = nil
      ask()
      if status == 0 then
        toasts.show("Time zone: " .. name:gsub("_", " "), { icon = "public", action = before and "Undo" or nil,
                    on_action = before and function() set_zone(before) end or nil })
      else
        toasts.show("The time zone wasn't changed" .. ((out or ""):match("%S") and (": " .. out:gsub("%s+$", "")) or ""),
                    { icon = icons.warning })
      end
    end)
  end

  local function zone_choice(name)
    local chosen = zone.value == name
    return Row {
      height = 44, padding = { 0, 14 }, gap = 12, radius = style.round(22), cursor = "pointer",
      background = chosen and style.secondary_container or style.clear,
      hovered = { background = style.hover(chosen and style.secondary_container or style.container_high,
                                           chosen and style.on_secondary_container or style.on_surface) },
      animate = { background = style.soft },
      on_click = function() if not chosen then set_zone(name) end end,
      Icon { chosen and "check" or "public", size = 20,
             color = chosen and style.on_secondary_container or style.on_variant },
      ui.text((name:gsub("_", " "):gsub("/", " / ")), { size = 14, grow = 1, max_lines = 1,
              color = chosen and style.on_secondary_container or style.on_surface }),
    }
  end

  sheets.zone = function()
    return {
      title = "Time zone",
      subtitle = zone.value or "",
      ui.search { id = "zone-search", height = 44, placeholder = "Search: a city or a region", focus = true,
                  value = zone_search.value, background = style.container_high,
                  on_change = function(t) zone_search.value = t end },
      function()
        local list = zones.value
        if not list then return ui.text("Looking…", { size = 13, color = style.on_variant }) end
        local q = zone_search.value:lower():gsub(" ", "_")
        local found = {}
        for _, z in ipairs(list) do if q == "" or z:lower():find(q, 1, true) then found[#found + 1] = z end end
        if #found == 0 then
          return ui.empty { icon = "public_off", title = "No zone is called that", text = "Zones are named by a city: Asia/Jakarta" }
        end
        local at
        for i, z in ipairs(found) do if z == zone.value then at = i end end
        return Scroll { id = "zones:" .. zone_search.value, grow = 1, fade = style.edge_fade, gap = 2, items = found,
                        row = zone_choice, key = function(z) return z end, row_height = 44, start = at }
      end,
    }
  end

  local function hours_value() return timefmt.twelve() and "12" or "24" end

  function date_page()
    ask()
    return {
      ui.section { "Time", icon = "schedule",
        function()
          clock.format("%M")
          return ui.row { id = "date-now", title = clock.format(timefmt.time()), leading = "schedule",
                          subtitle = clock.format("%A %-d %B %Y") .. (zone.value and zone.value ~= "" and ("  ·  " .. zone.value:gsub("_", " ")) or "") }
        end,
        (function()
          index_add("Time zone", "zone", "Where you are: the clock's offset")
          return function()
            return ui.row {
              id = "zone", title = "Time zone", leading = "public", selected = flashed("zone"),
              subtitle = busy.value == "zone" and "Changing… (it may ask for your password)" or "timedatectl; it may ask for your password",
              on_click = function()
                zone_search.value = ""
                if not zones.value then
                  exec.run("timedatectl list-timezones 2>/dev/null", function(out)
                    local list = {}
                    for z in (out or ""):gmatch("[^\n]+") do list[#list + 1] = z end
                    zones.value = list
                  end)
                end
                picking.value = picking.value ~= "zone" and "zone" or nil
              end,
              trailing = Row { gap = 8, align = "center",
                ui.text(((zone.value or "…"):gsub("_", " ")), { size = 14, color = style.on_variant }),
                Icon { icons.chevron, size = 18, color = style.on_variant } },
            }
          end
        end)(),
        switch_row { id = "ntp", title = "Set automatically", icon = "sync",
                     subtitle = function(on) return on and "From network time servers" or "Off: the clock keeps its own time" end,
                     on = function() return ntp.value == true end,
                     set = function(on)
                       exec.run("timedatectl set-ntp " .. (on and "true" or "false") .. " 2>&1", function() ask() end)
                     end },
      },
      ui.section { "Shown as", icon = "today",
        choice_row { id = "clock-hours", title = "Hours", icon = icons.clock, keys = "[clock] hours",
                     subtitle = "The bar, the calendar, the dashboard and notifications",
                     options = { { "24", "24-hour" }, { "12", "12-hour" } },
                     value = hours_value,
                     set = function(v) set("callia", "clock", "hours", v) end },
        choice_row { id = "week-start", title = "Weeks start on", icon = "date_range", keys = "[clock] week_start",
                     subtitle = "The calendar panel and Calendar",
                     options = { { "monday", "Monday" }, { "sunday", "Sunday" } },
                     value = function() return timefmt.sunday_first() and "sunday" or "monday" end,
                     set = function(v) set("callia", "clock", "week_start", v) end },
      },
    }
  end
end

-- Default apps: what opens links, folders, pictures, text, PDFs, video,
-- music and mail (xdg-mime, ~/.config/mimeapps.list), and the terminal
-- (livia's Super + Enter binding, as there's no xdg default for one). The
-- choices are the apps whose desktop files say they open that kind.
local default_apps_page
do
  local kinds = {
    { "browser", "Web browser", "public", { "x-scheme-handler/https", "x-scheme-handler/http", "text/html" } },
    { "mail", "Email", "mail", { "x-scheme-handler/mailto" } },
    { "files", "Files", "folder", { "inode/directory" } },
    { "images", "Pictures", "image", { "image/png", "image/jpeg", "image/gif", "image/webp", "image/svg+xml" } },
    { "text", "Text", "description", { "text/plain" } },
    { "pdf", "PDF documents", "picture_as_pdf", { "application/pdf" } },
    { "video", "Video", "movie", { "video/mp4", "video/x-matroska", "video/webm" } },
    { "music", "Music", "music_note", { "audio/mpeg", "audio/flac", "audio/ogg" } },
  }
  local desktop = state(nil) -- { [id] = { mime = { [type] = true }, terminal = bool, exec } }
  local current = state({})  -- kind -> desktop id

  local scan = [[
IFS=:; for d in "${XDG_DATA_HOME:-$HOME/.local/share}" ${XDG_DATA_DIRS:-/usr/local/share:/usr/share}; do
  [ -d "$d/applications" ] || continue
  for f in "$d"/applications/*.desktop; do
    [ -f "$f" ] || continue
    awk -v id="$(basename "$f")" -F= '
      /^\[/ { main = ($0 == "[Desktop Entry]") ; next }
      main && $1 == "MimeType" { mime = $2 }
      main && $1 == "Categories" { cat = $2 }
      main && $1 == "Exec" && exec == "" { exec = substr($0, 6) }
      main && $1 == "NoDisplay" { hide = $2 }
      main && $1 == "Hidden" { hide = $2 }
      END { if (hide != "true") print id "\t" mime "\t" cat "\t" exec }' "$f"
  done
done]]

  local function ask()
    exec.run(scan, function(out)
      local list = {}
      for line in (out or ""):gmatch("[^\n]+") do
        local id, mime, cat, cmd = line:match("^([^\t]*)\t([^\t]*)\t([^\t]*)\t(.*)$")
        if id and not list[id] then -- The first found wins, as XDG has it.
          local types = {}
          for m in mime:gmatch("[^;]+") do types[m] = true end
          list[id] = { mime = types, terminal = cat:find("TerminalEmulator", 1, true) ~= nil,
                       exec = cmd:gsub("%s*%%[fFuUdDnNickvm]", ""):gsub("^%s+", "") }
        end
      end
      desktop.value = list
    end)
    for _, k in ipairs(kinds) do
      exec.run("xdg-mime query default " .. k[4][1] .. " 2>/dev/null", function(out)
        local now = {}
        for key, v in pairs(current.value) do now[key] = v end
        now[k[1]] = (out or ""):match("^%s*(%S+)")
        current.value = now
      end)
    end
  end

  local function name_of(id)
    local a = id and apps.app((id:gsub("%.desktop$", "")))
    return a and a.name or (id and id:gsub("%.desktop$", "")) or "None"
  end

  local function choices_for(k)
    local list = {}
    for id, d in pairs(desktop.value or {}) do
      for _, m in ipairs(k[4]) do
        if d.mime[m] then list[#list + 1] = { id, name_of(id) } break end
      end
    end
    table.sort(list, function(a, b) return a[2]:lower() < b[2]:lower() end)
    return list
  end

  local function set_default(k, id)
    local before = current.value[k[1]]
    exec.run("xdg-mime default " .. quote(id) .. " " .. table.concat(k[4], " "), function()
      ask()
      toasts.show(k[2] .. ": " .. name_of(id), { icon = k[3], action = before and "Undo" or nil,
        on_action = before and function() exec.run("xdg-mime default " .. quote(before) .. " " .. table.concat(k[4], " "),
                                                   function() ask() end) end or nil })
    end)
  end

  -- The terminal: Super + Enter's command, from the terminals installed.
  local function terminal_now()
    local keys = require "keys"
    for _, b in ipairs(keys.list(watched.livia.value)) do
      if keys.same(b.combo, "mod+return") then return (b.action:match("^spawn%s+(.*)$")) end
    end
  end

  function default_apps_page()
    ask()
    for _, k in ipairs(kinds) do index_add(k[2], "default:" .. k[1], "The app that opens it") end
    index_add("Terminal", "default:terminal", "Super + Enter")
    return {
      function()
        if not desktop.value then return ui.text("Looking for apps…", { size = 13, color = style.on_variant }) end
        local section = { "Opens with", icon = "open_in_new", id = "defaults" }
        for _, k in ipairs(kinds) do
          local options = choices_for(k)
          local id = current.value[k[1]]
          section[#section + 1] = ui.row {
            id = "default:" .. k[1], title = k[2], leading = k[3], selected = flashed("default:" .. k[1]),
            subtitle = #options == 0 and "No app here says it opens these" or nil,
            trailing = #options > 0 and menu_button("default:" .. k[1], id or "", options,
                                                     function(v) set_default(k, v) end, id and name_of(id) or "None") or nil,
          }
        end
        -- The terminal.
        local terms, shown = {}, nil
        local now = terminal_now()
        for id, d in pairs(desktop.value) do
          if d.terminal and d.exec ~= "" then
            terms[#terms + 1] = { d.exec, name_of(id) }
            if now and (now == d.exec or now:match("^(%S+)") == d.exec:match("^(%S+)")) then shown = name_of(id) end
          end
        end
        table.sort(terms, function(a, b) return a[2]:lower() < b[2]:lower() end)
        section[#section + 1] = ui.row {
          id = "default:terminal", title = "Terminal", leading = "terminal", selected = flashed("default:terminal"),
          subtitle = "Super + Enter; it's a key binding in livia.conf",
          trailing = #terms > 0 and menu_button("default:terminal", now or "", terms, function(v)
            local before = conf.read(paths.livia)
            set("livia", "keys", "mod+return", "spawn " .. v)
            toasts.show("Terminal: " .. v, { icon = "terminal", action = "Undo",
                                             on_action = function() conf.restore(paths.livia, before) end })
          end, shown or now or "None") or nil,
        }
        return plain_section(section)
      end,
    }
  end
end

-- Idle: livia.conf's [idle], minutes without input before livia dims the
-- screens, locks, turns them off and suspends. livia applies them on save.
local idle_page
do
  local times = { { "0", "Never" }, { "1", "1 minute" }, { "2", "2 minutes" }, { "5", "5 minutes" },
                  { "10", "10 minutes" }, { "15", "15 minutes" }, { "30", "30 minutes" }, { "60", "1 hour" },
                  { "120", "2 hours" } }

  local function shown(v)
    for _, t in ipairs(times) do if t[1] == v then return t[2] end end
    return v .. " minutes"
  end

  local function time_row(key, title, icon, subtitle, disabled)
    index_add(title, "idle:" .. key, subtitle, "[idle] " .. key)
    return function()
      local v = tostring(get("livia", "idle", key, 0))
      local off = disabled and disabled()
      return ui.row {
        id = "idle:" .. key, title = title, leading = icon, selected = flashed("idle:" .. key),
        subtitle = off or subtitle,
        trailing = not off and menu_button("idle:" .. key, v, times,
                                           function(x) set("livia", "idle", key, x) end, shown(v)) or nil,
      }
    end
  end

  local function no_locker()
    if (get("livia", "idle", "lock_command", "") or "") == "" then return "Set what locks, below, first" end
  end

  function idle_page()
    return {
      ui.section { "When you're away", icon = "bedtime",
        time_row("dim_after", "Dim the screens", "brightness_low", "Half dark; any input brings them back"),
        time_row("lock_after", "Lock", "lock", "Runs what locks", no_locker),
        time_row("screen_off_after", "Turn the screens off", "desktop_access_disabled", "The windows stay where they are"),
        time_row("suspend_after", "Suspend", "bedtime", "Sleep; locks first when there's something that locks"),
      },
      ui.section { "Locking", icon = "lock",
        field_row { id = "idle:lock_command", title = "What locks", icon = "terminal",
                    subtitle = "A command for ext-session-lock, such as swaylock; empty, none",
                    placeholder = "swaylock -f", width = 220,
                    value = function() return get("livia", "idle", "lock_command", "") or "" end,
                    set = function(v) set("livia", "idle", "lock_command", v) end },
        ui.row { id = "idle:inhibit", title = "A video playing holds these off", leading = "smart_display",
                 subtitle = "Any app that asks to keep the screen on, while its window is shown" },
      },
    }
  end
end

local displays_page
do

-- Displays: livia.conf's [monitor], one block per output by name, which
-- livia applies on save. What the outputs are and can do comes from the
-- compositor (compositor.displays()). A change is tried at once and asked
-- about: kept, or put back after 15 seconds by itself, in case the screen
-- it left can't be seen.

local monitor_order = { "name", "enabled", "mode", "scale", "transform", "position" }
local transforms = { [0] = "normal", "90", "180", "270", "flipped", "flipped-90", "flipped-180", "flipped-270" }
local trial = state(nil) -- { before = livia.conf's text, left = seconds } while a change waits for Keep.
local trial_timer

local function trial_end(keep)
  if trial_timer then trial_timer:stop() trial_timer = nil end
  local t = trial.value
  trial.value = nil
  if t and not keep then conf.restore(paths.livia, t.before) end
end

local function trial_tick()
  trial_timer = callia.after(1, function()
    local t = trial.value
    if not t then return end
    if t.left <= 1 then
      trial_end(false)
      toasts.show("Displays put back as they were", { icon = "undo" })
      return
    end
    trial.value = { before = t.before, left = t.left - 1 }
    trial_tick()
  end)
end

local function monitor_blocks() return conf.blocks(watched.livia.value, "monitor") end

-- One output's [monitor] changed (false takes a key out): written, then
-- tried. A change made while one is being tried keeps the first's before.
local function monitor_change(name, changes)
  local blocks, found = monitor_blocks(), nil
  for _, block in ipairs(blocks) do if block.name == name then found = block end end
  if not found then found = { name = name } blocks[#blocks + 1] = found end
  for key, value in pairs(changes) do
    if value == false then found[key] = nil else found[key] = value end
  end
  local before = trial.value and trial.value.before or conf.read(paths.livia)
  conf.set_blocks(paths.livia, "monitor", blocks, { before = "rule", order = monitor_order })
  if trial_timer then trial_timer:stop() end
  trial.value = { before = before, left = 15 }
  trial_tick()
end

local function hz(refresh) return refresh and refresh > 0 and string.format("%.0f Hz", refresh) or "" end
local function mode_text(w, h, refresh)
  return refresh and refresh > 0 and string.format("%dx%d@%.3f", w, h, refresh):gsub("0+$", ""):gsub("%.$", "")
         or string.format("%dx%d", w, h)
end

-- The size an output takes in the layout: its mode, turned, over its scale.
local function logical(d)
  local w, h = d.width or 0, d.height or 0
  if (d.transform or 0) % 2 == 1 then w, h = h, w end
  local scale = d.scale and d.scale > 0 and d.scale or 1
  return math.floor(w / scale + 0.5), math.floor(h / scale + 0.5)
end

local function display_title(d)
  local about = d.make and d.model and (d.make .. " " .. d.model) or d.description
  if d.name and d.name:match("^eDP") then about = "Built-in screen" end
  return about and about ~= "" and about or d.name
end

local chosen_display = state(nil)

-- The outputs as they're arranged, drawn small; a click picks one.
local function arrangement(list, width)
  local on = {}
  for _, d in ipairs(list) do if d.enabled and d.width then on[#on + 1] = d end end
  if #on == 0 then return nil end
  local x0, y0, x1, y1 = math.huge, math.huge, -math.huge, -math.huge
  for _, d in ipairs(on) do
    local w, h = logical(d)
    x0, y0 = math.min(x0, d.x), math.min(y0, d.y)
    x1, y1 = math.max(x1, d.x + w), math.max(y1, d.y + h)
  end
  local area_w, area_h = width - 48, 180
  local k = math.min(area_w / math.max(1, x1 - x0), area_h / math.max(1, y1 - y0))
  local used_w, used_h = (x1 - x0) * k, (y1 - y0) * k
  local boxes = { width = math.floor(used_w), height = math.floor(used_h), align = "start", justify = "start" }
  for _, d in ipairs(on) do
    local w, h = logical(d)
    local picked = (chosen_display.value or on[1].name) == d.name
    boxes[#boxes + 1] = Column {
      id = "display-box:" .. d.name, width = math.max(24, math.floor(w * k) - 4), height = math.max(24, math.floor(h * k) - 4),
      translate_x = math.floor((d.x - x0) * k) + 2, translate_y = math.floor((d.y - y0) * k) + 2,
      radius = style.round(14), cursor = "pointer", justify = "center", align = "center", gap = 2,
      background = picked and style.primary_container or style.container_high,
      hovered = { background = style.hover(picked and style.primary_container or style.container_highest or style.container_high,
                                           picked and style.on_primary_container or style.on_surface) },
      animate = { background = style.soft, translate_x = style.slide, translate_y = style.slide,
                  width = style.slide, height = style.slide },
      on_click = function() chosen_display.value = d.name end,
      ui.text(d.name, { size = 13, weight = "semibold",
                        color = picked and style.on_primary_container or style.on_surface }),
      ui.text(string.format("%dx%d", w, h), { size = 11,
                        color = picked and style.on_primary_container or style.on_variant }),
    }
  end
  return Box { id = "arrangement", self = "stretch", height = area_h + 32, padding = 16, radius = style.round(24),
               background = style.container_low, Box(boxes) }
end

local function display_rows(d, list)
  local rows = {}
  local others = 0
  for _, o in ipairs(list) do if o.enabled and o.name ~= d.name then others = others + 1 end end
  rows[#rows + 1] = ui.row {
    id = "display-on", title = "On", leading = "power_settings_new",
    subtitle = d.enabled and others == 0 and "The only screen on can't be turned off here" or nil,
    trailing = ui.switch { id = "display-on:switch", on = d.enabled, disabled = d.enabled and others == 0,
                           on_change = function(on)
                             if not on and others == 0 then return end
                             monitor_change(d.name, { enabled = on and false or "false" })
                           end },
  }
  if not d.enabled then return rows end
  -- Sizes, largest first; each one's rates.
  local sizes, rates, preferred = {}, {}, nil
  for _, m in ipairs(d.modes or {}) do
    local key = m.width .. "x" .. m.height
    if not rates[key] then rates[key] = {} sizes[#sizes + 1] = { m.width, m.height } end
    table.insert(rates[key], m.refresh)
    if m.preferred then preferred = key end
  end
  table.sort(sizes, function(a, b) return a[1] * a[2] > b[1] * b[2] end)
  local current = d.width and (d.width .. "x" .. d.height) or ""
  if #sizes > 0 then
    local options = {}
    for _, size in ipairs(sizes) do
      local key = size[1] .. "x" .. size[2]
      options[#options + 1] = { key, size[1] .. " × " .. size[2] .. (key == preferred and "  (its own)" or "") }
    end
    rows[#rows + 1] = ui.row {
      id = "display-mode", title = "Resolution", leading = "aspect_ratio",
      trailing = menu_button("display-mode", current, options, function(key)
        monitor_change(d.name, { mode = key })
      end, d.width and (d.width .. " × " .. d.height) or "—"),
    }
    local here = rates[current] or {}
    table.sort(here, function(a, b) return a > b end)
    if #here > 1 then
      local rate_options = {}
      for _, r in ipairs(here) do rate_options[#rate_options + 1] = { string.format("%.3f", r), hz(r) .. string.format("  (%.2f)", r) } end
      rows[#rows + 1] = ui.row {
        id = "display-refresh", title = "Refresh rate", leading = "speed",
        trailing = menu_button("display-refresh", string.format("%.3f", d.refresh or 0), rate_options, function(r)
          monitor_change(d.name, { mode = mode_text(d.width, d.height, tonumber(r)) })
        end, hz(d.refresh)),
      }
    end
  end
  local scale_now = format(d.scale or 1)
  local scale_options = { { "1", "100%" }, { "1.25", "125%" }, { "1.5", "150%" }, { "1.75", "175%" }, { "2", "200%" } }
  local listed = false
  for _, o in ipairs(scale_options) do if o[1] == scale_now then listed = true end end
  if not listed then table.insert(scale_options, 1, { scale_now, percent(d.scale or 1) }) end
  rows[#rows + 1] = ui.row {
    id = "display-scale", title = "Scale", leading = "zoom_in",
    subtitle = "Bigger text and controls; apps that can draw sharp at it do",
    trailing = ui.segmented { id = "display-scale:choice", value = scale_now, options = scale_options,
                              on_change = function(v) monitor_change(d.name, { scale = v }) end },
  }
  rows[#rows + 1] = ui.row {
    id = "display-rotation", title = "Rotation", leading = "screen_rotation",
    trailing = ui.segmented { id = "display-rotation:choice", value = transforms[d.transform or 0] or "normal",
                              options = { { "normal", "None" }, { "90", "90°" }, { "180", "180°" }, { "270", "270°" } },
                              on_change = function(v) monitor_change(d.name, { transform = v }) end },
  }
  -- Beside another one that's on: this one's place from that one's.
  local other
  for _, o in ipairs(list) do if o.enabled and o.width and o.name ~= d.name then other = other or o end end
  if other then
    local ow, oh = logical(other)
    local w, h = logical(d)
    local side = d.x >= other.x + ow and "right" or d.x + w <= other.x and "left"
                 or d.y + h <= other.y and "above" or d.y >= other.y + oh and "below" or "right"
    rows[#rows + 1] = ui.row {
      id = "display-place", title = "Placed", leading = "view_column_2",
      subtitle = "Beside " .. other.name .. "; the pointer crosses where they meet",
      trailing = ui.segmented { id = "display-place:choice", value = side,
        options = { { "left", "Left" }, { "right", "Right" }, { "above", "Above" }, { "below", "Below" } },
        on_change = function(v)
          local x, y = other.x, other.y
          if v == "left" then x = other.x - w elseif v == "right" then x = other.x + ow
          elseif v == "above" then y = other.y - h else y = other.y + oh end
          -- The other one pinned where it is, so the two can't trade places.
          local blocks = monitor_blocks()
          local pinned
          for _, b in ipairs(blocks) do if b.name == other.name then pinned = b end end
          if not pinned or not pinned.position then
            if not pinned then pinned = { name = other.name } blocks[#blocks + 1] = pinned end
            pinned.position = other.x .. "," .. other.y
            conf.set_blocks(paths.livia, "monitor", blocks, { before = "rule", order = monitor_order })
          end
          monitor_change(d.name, { position = x .. "," .. y })
        end },
    }
  end
  rows[#rows + 1] = ui.row {
    id = "display-reset", title = "As it comes", leading = icons.reset,
    subtitle = "Its own resolution, 100%, placed after the others",
    trailing = ui.button { "Reset", kind = "text", on_click = function()
      local blocks, kept = monitor_blocks(), {}
      for _, b in ipairs(blocks) do if b.name ~= d.name then kept[#kept + 1] = b end end
      local before = trial.value and trial.value.before or conf.read(paths.livia)
      conf.set_blocks(paths.livia, "monitor", kept, { before = "rule", order = monitor_order })
      trial.value = { before = before, left = 15 }
      if trial_timer then trial_timer:stop() end
      trial_tick()
    end },
  }
  return rows
end

function displays_page()
  index_add("Resolution", "display-mode", "The screen's size in pixels")
  index_add("Refresh rate", "display-refresh", "Hz")
  index_add("Scale", "display-scale", "Bigger text and controls, HiDPI")
  index_add("Rotation", "display-rotation", "Portrait, upside down")
  index_add("Arrangement", "arrangement", "Where each screen is, beside the others")
  return {
    function()
      local t = trial.value
      if not t then return nil end
      return Row {
        id = "trial", padding = { 12, 12, 12, 20 }, gap = 12, align = "center", radius = style.round(20),
        background = style.tertiary_container,
        enter = { opacity = 0, translate_y = -8 }, exit = { opacity = 0 },
        animate = { opacity = style.fade, translate_y = style.slide },
        Icon { "timer", size = 22, color = style.on_tertiary_container },
        ui.text("Keep these display settings? Put back in " .. t.left .. " s",
                { size = 14, weight = "semibold", grow = 1, color = style.on_tertiary_container }),
        ui.button { "Put back", kind = "text", on_click = function() trial_end(false) end },
        ui.button { "Keep", kind = "filled", on_click = function() trial_end(true) end },
      }
    end,
    function()
      local list = compositor.displays()
      if not list then
        return ui.empty { icon = "desktop_access_disabled", title = "The displays can't be read",
                          text = "livia tells callia about them; another compositor may not" }
      end
      if #list == 0 then
        return ui.empty { icon = "desktop_access_disabled", title = "No displays" }
      end
      local d
      for _, o in ipairs(list) do if o.name == chosen_display.value then d = o end end
      d = d or list[1]
      local column = { gap = 22, align = "stretch", arrangement(list, page_width()) }
      -- Off ones can't be clicked in the arrangement: chips for every one.
      if #list > 1 then
        local chips = { gap = 8 }
        for _, o in ipairs(list) do
          chips[#chips + 1] = ui.chip { o.name .. (o.enabled and "" or " (off)"), id = "display-chip:" .. o.name,
                                        selected = o.name == d.name,
                                        on_click = function() chosen_display.value = o.name end }
        end
        column[#column + 1] = Row(chips)
      end
      local rows = display_rows(d, list)
      column[#column + 1] = plain_section { display_title(d) .. " · " .. d.name, icon = "monitor",
                                            table.unpack(rows) }
      return Column(column)
    end,
  }
end
end

-- Screenshots: shot.conf.

local function shot_switch(t)
  t.on = function() return get("shot", t.section, t.key, t.default) end
  t.set = function(on) set("shot", t.section, t.key, tostring(on)) end
  return switch_row(t)
end

local function screenshots()
  return {
    ui.section { "Saving", icon = "download",
      field_row { id = "shots", title = "Folder", icon = icons.folder, width = 240,
                  subtitle = "Where Print saves them",
                  value = function() return get("shot", "save", "directory", "~/Pictures/Screenshots") end,
                  set = function(text) if text:match("%S") then set("shot", "save", "directory", text) end end,
                  extra = ui.icon_button {
                    icons.open, id = "shots:open",
                    on_click = function()
                      local folder = get("shot", "save", "directory", "~/Pictures/Screenshots"):gsub("^~", home)
                      exec.run("mkdir -p " .. quote(folder) .. " && xdg-open " .. quote(folder))
                    end,
                  } },
      shot_switch { id = "clipboard", title = "Copy to the clipboard", icon = icons.clipboard,
                    section = "save", key = "clipboard", default = true },
      shot_switch { id = "notify", title = "Show a notification", icon = icons.bell,
                    subtitle = "With buttons to open it or show it in the folder",
                    section = "save", key = "notify", default = true },
      shot_switch { id = "view", title = "Open each one", icon = icons.open,
                    section = "save", key = "open", default = false },
    },
    ui.section { "Capturing", icon = "photo_camera",
      shot_switch { id = "cursor", title = "Include the pointer", icon = icons.pointer,
                    section = "capture", key = "cursor", default = false },
    },
  }
end

-- Devices: the shell's panels.

local function devices()
  return {
    ui.section { "Devices", icon = "devices",
      function()
        local output = audio.output
        return link_row {
          id = "sound", title = "Sound", icon = icons.sound,
          subtitle = output.present and ((output.name or "Output") .. ", " .. (output.muted and "muted" or percent(output.volume)))
                     or "No output",
          on_click = function() current.value = "sound" end,
        }
      end,
      function()
        return link_row {
          id = "bluetooth", title = "Bluetooth", icon = icons.bluetooth,
          subtitle = not bluetooth.present and "No adapter" or not bluetooth.powered and "Off"
                     or bluetooth.connected > 0 and ("Connected to " .. (bluetooth.device or "a device")) or "On",
          on_click = function() exec.run("callia msg bluetooth show") end,
        }
      end,
      function()
        return link_row {
          id = "wifi", title = "Wi-Fi", icon = icons.wifi,
          subtitle = network.kind == "wifi" and network.ssid and ("Connected to " .. network.ssid)
                     or network.kind == "ethernet" and "On ethernet" or network.connected and "Connected"
                     or "Not connected",
          on_click = function() exec.run("callia msg wifi show") end,
        }
      end,
    },
  }
end

-- Login: the login screen. Its system part (/etc/login.conf, the theme's
-- options in /etc/login.conf.d/THEME.conf, greetd's autologin) is changed
-- in copies, previewed from them and put in place by Apply, which asks for
-- the password (login-theme apply, through pkexec). Your part (sharing
-- your look, your picture) is your folder in /var/lib/login: no password.

local login = {
  themes = os.getenv("LOGIN_THEMES") or "/usr/share/login/themes",
  conf = os.getenv("LOGIN_CONF") or "/etc/login.conf",
  greetd = os.getenv("LOGIN_GREETD_CONF") or "/etc/greetd/config.toml",
  shared = os.getenv("LOGIN_SHARED") or "/var/lib/login",
  sessions = os.getenv("LOGIN_SESSIONS") or "/usr/share/wayland-sessions",
}
local me = os.getenv("USER") or ""
local mine = login.shared .. "/" .. me          -- Your folder, the login screen reads it.
local login_cache = xdg("XDG_CACHE_HOME", ".cache") .. "/callia/login"
local stage = login_cache .. "/stage"           -- What Apply puts in /etc.
local stage_conf = stage .. "/login.conf"

local function read_file(path)
  local file = io.open(path, "r")
  if not file then return nil end
  local text = file:read("a")
  file:close()
  return text
end
-- text nil takes the file away.
local function write_file(path, text)
  if text == nil then os.remove(path) return end
  os.execute("mkdir -p " .. quote(path:match("^(.*)/")))
  local file = io.open(path .. ".new", "w")
  if not file then return end
  file:write(text)
  file:close()
  os.rename(path .. ".new", path)
end
-- A name that's safe in a path and a command.
local function plain(name) return name and name:match("^[%w_][%w_.%-]*$") ~= nil end

-- Fresh copies each time Settings starts: nothing is half-applied from before.
os.execute("rm -rf " .. quote(stage) .. " " .. quote(login_cache) .. "/preview-* " .. quote(login_cache) .. "/avatar-*")
write_file(stage_conf, read_file(login.conf))

local etc_conf = files.read(login.conf)
local staged_conf = files.read(stage_conf)
local greetd_conf = files.read(login.greetd)
local my_look = files.read(mine .. "/look.conf")

local function login_value(key, default)
  return conf.value(conf.parse(staged_conf.value), "login", key, default)
end
local function login_set(key, value) conf.set(stage_conf, "login", key, value) end

-- What's installed: themes { name, title, about }, users { name, real },
-- sessions { id, name }; each a state, filled when its command answers.
local themes, users, sessions = state(nil), state({}), state({})
-- Each theme's files: its defaults (theme.conf, then theme.conf.user) and
-- the overrides, /etc's and the copy's.
local theme_files = {}
local previews = {}  -- A theme's preview: a state with the picture's path.
local problems = {}  -- What --check said was wrong with it, a state.

-- The previews, drawn one at a time by callia greeter --check from the
-- copies: what Apply would give.
local queue, drawing, drawn = {}, false, 0
local function draw_next()
  if drawing or #queue == 0 then return end
  local name = table.remove(queue, 1)
  drawing = true
  drawn = drawn + 1
  local out = login_cache .. "/preview-" .. name .. "-" .. drawn .. ".png"
  exec.run("LOGIN_CONF=" .. quote(stage_conf) .. " callia greeter --check -t " .. quote(name) ..
           " -o " .. quote(out) .. " -w 960 -H 600 2>&1", function(output, status)
    drawing = false
    local said = {}
    for line in output:gmatch("[^\n]+") do
      if line:match("^  ") and not line:match("^  api ") and not line:match("^  drew ")
         and not line:match("^  no problems") then
        said[#said + 1] = line:match("^%s*(.-)%s*$")
      end
    end
    problems[name].value = status ~= 0 and #said > 0 and said or nil
    if read_file(out) then
      local before = previews[name].value
      previews[name].value = out
      if before then os.remove(before) end
    end
    draw_next()
  end)
end
local function draw(name)
  for _, waiting in ipairs(queue) do if waiting == name then return end end
  queue[#queue + 1] = name
  draw_next()
end

local function add_theme(name)
  local etc = login.conf .. ".d/" .. name .. ".conf"
  local copy = stage .. "/login.conf.d/" .. name .. ".conf"
  write_file(copy, read_file(etc))
  local folder = login.themes .. "/" .. name
  theme_files[name] = {
    copy = copy,
    etc = files.read(etc),
    staged = files.read(copy),
    defaults = files.read(folder .. "/theme.conf"),
    user = files.read(folder .. "/theme.conf.user"),
  }
  previews[name] = state(nil)
  problems[name] = state(nil)
  -- Drawn again once an option has rested.
  callia.on_change(function() return theme_files[name].staged.value or "" end,
                   function() later("preview:" .. name, function() draw(name) end) end)
  draw(name)
end

exec.run("for d in " .. quote(login.themes) .. "/*/; do [ -f \"$d/metadata.conf\" ] && basename \"$d\"; done",
  function(output)
    local list = {}
    for name in output:gmatch("[^\n]+") do
      if plain(name) then
        local meta = conf.parse(read_file(login.themes .. "/" .. name .. "/metadata.conf"))
        local m = meta[""] or {}
        list[#list + 1] = { name = name, title = m.name or name, about = m.description }
        add_theme(name)
      end
    end
    themes.value = list
  end)

exec.run("getent passwd", function(output)
  local list = {}
  local low, high = login_value("min_uid", 1000), login_value("max_uid", 60000)
  for line in output:gmatch("[^\n]+") do
    local name, uid, gecos, shell = line:match("^([^:]*):[^:]*:(%d+):%d*:([^:]*):[^:]*:([^:]*)$")
    uid = tonumber(uid)
    if uid and uid >= low and uid <= high and not shell:match("nologin$") and not shell:match("/false$") then
      list[#list + 1] = { name = name, real = gecos:match("^([^,]*)") }
    end
  end
  users.value = list
end)

exec.run("grep -H '^Name=' " .. quote(login.sessions) .. "/*.desktop", function(output)
  local list = {}
  for id, name in output:gmatch("([^/\n]+)%.desktop:Name=([^\n]*)") do
    if plain(id) then list[#list + 1] = { id = id, name = name } end
  end
  sessions.value = list
end)

-- Autologin: greetd's [initial_session], once at boot. The copy is a
-- state: nil while it's as greetd's config says.
local autologin = state(nil)
local function autologin_now()
  local section = conf.parse(greetd_conf.value).initial_session
  return section ~= nil and section.user == me
end
local function autologin_on()
  if autologin.value ~= nil then return autologin.value end
  return autologin_now()
end
local function session_default()
  local chosen = login_value("session", "")
  if chosen ~= "" then return chosen end
  for _, s in ipairs(sessions.value) do if s.id == "livia" then return "livia" end end
  return sessions.value[1] and sessions.value[1].id or "livia"
end

local function changed()
  if not themes.value then return false end -- Read, so what reads this is built again with them.
  if (staged_conf.value or "") ~= (etc_conf.value or "") then return true end
  for _, f in pairs(theme_files) do
    if (f.staged.value or "") ~= (f.etc.value or "") then return true end
  end
  return autologin.value ~= nil and autologin.value ~= autologin_now()
end

local applying = state(nil) -- "busy" while it runs, or what went wrong.

local function revert()
  write_file(stage_conf, read_file(login.conf))
  for name, f in pairs(theme_files) do write_file(f.copy, read_file(login.conf .. ".d/" .. name .. ".conf")) end
  autologin.value = nil
  applying.value = nil
end

local function login_theme(arguments, done)
  exec.run("login-theme " .. arguments .. " 2>&1", function(output, status)
    if status == 0 then done(nil) return end
    -- pkexec: 126 when the password dialog is dismissed, 127 when it isn't answered
    -- or there's no polkit agent to show it.
    if output:match("No authentication agent") then
      done("Not applied: no polkit agent is running to ask for the password")
    elseif (status == 126 or status == 127) and not output:match("login%-theme:") then
      done("Not applied: the password wasn't given")
    else
      done(output:match("login%-theme: ([^\n]*)") or output:match("([^\n]+)") or ("It failed (" .. status .. ")"))
    end
  end)
end

local function apply()
  local arguments = "apply " .. quote(stage)
  if autologin.value ~= nil and autologin.value ~= autologin_now() then
    arguments = arguments .. (autologin.value and " --autologin " .. quote(me) .. " " .. quote(session_default())
                              or " --no-autologin")
  end
  applying.value = "busy"
  login_theme(arguments, function(problem)
    applying.value = problem
    if not problem then
      autologin.value = nil
      toasts.show("The login screen is applied", { icon = "check" })
    end
  end)
end

-- f() once your folder is there: made (with the password) if it isn't.
local function with_folder(f)
  exec.run("test -d " .. quote(mine) .. " -a -w " .. quote(mine), function(_, status)
    if status == 0 then f() return end
    os.execute("mkdir -p " .. quote(login_cache .. "/empty"))
    login_theme("apply " .. quote(login_cache .. "/empty") .. " --user-folder " .. quote(me), function(problem)
      if problem then applying.value = problem else f() end
    end)
  end)
end

-- A picture chosen with files' picker: done(path), not on cancel.
local function pick_picture(title, done)
  exec.run("files --pick --title " .. quote(title) ..
           " --filter 'Pictures:image/png;image/jpeg;image/gif;*.svg'", function(output, status)
    local path = output:match("^%s*(.-)%s*$")
    if status == 0 and path ~= "" then done(path) end
  end)
end
local function pick_folder(title, done)
  exec.run("files --pick --directory --title " .. quote(title), function(output, status)
    local path = output:match("^%s*(.-)%s*$")
    if status == 0 and path ~= "" then done(path) end
  end)
end
-- Into your folder, readable by the login screen (your home isn't).
local function share_copy(source, target, done)
  with_folder(function()
    os.execute("mkdir -p " .. quote(target:match("^(.*)/")))
    exec.run("cp -- " .. quote(source) .. " " .. quote(target .. ".new") .. " && chmod 644 " ..
             quote(target .. ".new") .. " && mv -- " .. quote(target .. ".new") .. " " .. quote(target),
             function(_, status) if status == 0 then done() end end)
  end)
end

-- A theme's options, from the comments in its theme.conf: each section's
-- keys with what's said above them, and a kind guessed from the key and
-- its default.

local function words_listed(about, value)
  local text = about:gsub("%b()", "")
  for list, last in text:gmatch("([%w_][%w_, ]*) or ([%w_]+)") do
    local words, ok = {}, true
    for piece in (list .. ","):gmatch("([^,]*),") do
      local chunk = piece:match("^%s*(.-)%s*$")
      if chunk:match("^[%w_]+$") then words[#words + 1] = chunk elseif chunk ~= "" then ok = false end
    end
    words[#words + 1] = last
    if ok and #words >= 2 and #words <= 6 then
      for _, word in ipairs(words) do if word == value then return words end end
    end
  end
end

local function kind_of(key, default, choices)
  if default == "true" or default == "false" then return "switch" end
  if tonumber(default) then return "number" end
  if key:match("font$") then return "font" end
  if default:match("^#%x%x%x%x%x%x$") or key:match("colou?r$") or key == "tint" or key:match("_from$")
     or key:match("_to$") then
    return "colour"
  end
  if key:match("image$") or key:match("picture$") then return "picture" end
  if key:match("folder$") then return "folder" end
  if choices then return "choice" end
  return "text"
end

local function theme_options(text)
  local sections, current, about, following, choices = {}, nil, {}, false, nil
  for line in ((text or "") .. "\n"):gmatch("([^\n]*)\n") do
    local name = line:match("^%s*%[(.-)%]%s*$")
    if name then
      current = { name = name, items = {} }
      sections[#sections + 1] = current
      about, following = {}, false
    elseif line:match("^%s*[#;]") then
      if following then about, following = {}, false end
      about[#about + 1] = line:gsub("^%s*[#;]%s?", "")
    else
      local key, value = line:match("^%s*([%w_.%-]+)%s*=%s*(.-)%s*$")
      if key and not current then -- Keys before any [section]: greeter.config has them too.
        current = { name = "", items = {} }
        sections[#sections + 1] = current
      end
      if key then
        local said = table.concat(about, " ")
        -- Keys right under another share its comment: shown on the first.
        if not following then choices = words_listed(said, value)
        elseif choices then
          local fits = false
          for _, word in ipairs(choices) do fits = fits or word == value end
          if not fits then choices = nil end
        end
        current.items[#current.items + 1] = {
          key = key, default = value, about = not following and said ~= "" and said or nil,
          kind = kind_of(key, value, choices), choices = choices,
        }
        following = true
      elseif not line:match("%S") then
        about, following = {}, false
      end
    end
  end
  return sections
end

-- The colours one can pick: your palette as the login screen gets it,
-- else the desktop's.
local palette_names = { "background", "foreground", "accent", "highlight", "muted",
                        "selection_background", "border_inactive", "urgent" }
local function palette()
  local colors = conf.parse(my_look.value).colors or {}
  local list = {}
  for _, name in ipairs(palette_names) do
    local color = colors[name] or tostring(theme[name] or "")
    if color:match("^#%x%x%x%x%x%x$") then list[#list + 1] = color end
  end
  return list
end

local function colour_control(id, value, set_value)
  return Row {
    gap = 8,
    Box {
      function()
        local open = menu.value == id
        return Box {
          id = id .. ":swatch", width = 36, height = 36, radius = style.round(18), cursor = "pointer",
          background = value ~= "" and value or style.container_high,
          ring = open and 2.5 or 0, animate = { ring = style.soft },
          on_click = function() menu.value = not open and id or nil end,
          value == "" and Icon { icons.palette, size = 16, color = style.on_variant } or nil,
        }
      end,
      function()
        if menu.value ~= id then return nil end
        local swatches = { gap = 6 }
        for i, color in ipairs(palette()) do
          swatches[#swatches + 1] = Box {
            id = id .. ":colour" .. i, width = 30, height = 30, radius = style.round(15), cursor = "pointer",
            background = color, ring = color == value and 2.5 or 0,
            hovered = { scale = 1.02 }, pressed = { scale = 0.95 }, animate = { scale = style.quick, ring = style.soft },
            on_click = function() menu.value = nil set_value(color) end,
          }
        end
        return Popup {
          place = "below", id = id .. ":palette", on_close = function() menu.value = nil end,
          padding = 12, gap = 10, radius = style.round(18), align = "stretch",
          background = style.container_high, shadow = style.shadow,
          enter = { opacity = 0, translate_y = -4 }, animate = { opacity = style.quick, translate_y = style.quick },
          ui.text("Your palette", { size = 12, weight = "semibold", color = style.on_variant }),
          Row(swatches),
          ui.button { "The theme's own", kind = "text", on_click = function() menu.value = nil set_value(nil) end },
        }
      end,
    },
    ui.field { id = id .. ":field", width = 100, value = value, placeholder = "Palette",
               on_submit = function(text)
                 text = text:match("^%s*(.-)%s*$")
                 if text == "" then set_value(nil) elseif text:match("^#%x%x%x%x%x%x$") then set_value(text) end
               end },
  }
end

-- One option's row: its value is the copy's override, else the theme's.
local function option_row(name, section, item)
  local f = theme_files[name]
  local id = "option:" .. name .. ":" .. section .. ":" .. item.key
  local function override() return (conf.parse(f.staged.value)[section] or {})[item.key] end
  local function value()
    local v = override()
    if v ~= nil then return v end
    v = (conf.parse(f.user.value)[section] or {})[item.key]
    if v ~= nil then return v end
    return item.default
  end
  local function set_value(v) conf.set(f.copy, section, item.key, v) end
  if item.kind == "font" then
    font_targets[id] = { title = label(item.key), current = function() return value() end,
                         choose = function(family) set_value(family) end }
  end
  return function()
    local now = value()
    local trailing
    if item.kind == "switch" then
      trailing = ui.switch { id = id .. ":switch", on = now == "true",
                             on_change = function(on) set_value(tostring(on)) end }
    elseif item.kind == "choice" and #item.choices <= 3 then
      local options = {}
      for _, word in ipairs(item.choices) do options[#options + 1] = { word, label(word) } end
      trailing = ui.segmented { id = id .. ":choice", value = now, options = options, on_change = set_value }
    elseif item.kind == "choice" then
      local options = {}
      for _, word in ipairs(item.choices) do options[#options + 1] = { word, label(word) } end
      trailing = menu_button(id, label(now), options, set_value)
    elseif item.kind == "colour" then
      trailing = colour_control(id, now, set_value)
    else
      local width = item.kind == "number" and 80 or 170
      local extra
      if item.kind == "font" then
        extra = font_picker(id)
      elseif item.kind == "picture" or item.kind == "folder" then
        extra = ui.icon_button { icons.folder, id = id .. ":pick", on_click = function()
          local function chosen(path)
            if item.kind == "folder" then set_value(path) return end
            -- A copy in your folder: the login screen can't read your home.
            local base = path:match("([^/]+)$"):gsub("[^%w_.%-]", "_")
            local target = mine .. "/pictures/" .. base
            share_copy(path, target, function() set_value(target) end)
          end
          if item.kind == "folder" then pick_folder("Choose a folder of pictures", chosen)
          else pick_picture("Choose a picture", chosen) end
        end }
      end
      trailing = Row {
        gap = 6,
        ui.field { id = id .. ":field", width = width, value = now, placeholder = "Unset",
                   on_submit = function(text)
                     text = text:match("^%s*(.-)%s*$")
                     if item.kind == "number" and not tonumber(text) then return end
                     set_value(text)
                   end },
        extra,
      }
    end
    local reset = override() ~= nil and ui.icon_button {
      icons.reset, id = id .. ":reset", size = 32, on_click = function() set_value(nil) end,
    } or Box { width = 32 }
    local kind_icon = ({ switch = "toggle_on", choice = "list", colour = "palette", number = "123", font = "match_case",
                         picture = "image", folder = "folder" })[item.kind] or "edit"
    return ui.row {
      id = id, title = label(item.key), subtitle = item.about, subtitle_width = 200, leading = kind_icon,
      trailing = Row { gap = 6, trailing, reset },
    }
  end
end

-- The theme under the pointer: the hero tries it on.
local login_hover = state(nil)

local function theme_title(name)
  for _, t in ipairs(themes.value or {}) do if t.name == name then return t.title, t.about end end
  return name
end

-- The hero: the login screen as Apply would leave it, drawn by the greeter
-- itself from the copies (or the theme under the pointer, tried on), at
-- 16:10 and as large as the page allows; what's in use or waiting, Revert,
-- Try it and Apply on it.
local function login_hero()
  local width = page_width()
  local chosen = login_value("theme", "callia")
  local trying = login_hover.value and login_hover.value ~= chosen and login_hover.value or nil
  local name = trying or chosen
  local preview = previews[name] and previews[name].value
  local height = math.floor(math.min(460, width * 0.625))
  local w = math.min(width, math.floor(height / 0.625))
  local dirty = changed()
  local busy = applying.value == "busy"
  local status = busy and { "hourglass_top", "Applying…" } or trying and { "visibility", "Trying it on" }
    or dirty and { "edit", "Not applied yet" } or { "check", "In use" }
  -- The picture alone: the screen's own corners hold its own controls, so
  -- the hero's go in a row under it.
  local picture = Box {
    id = "login-hero", width = w, height = height, radius = style.round(32), clip = true,
    background = style.container,
    preview and Image { preview, id = "login-hero:" .. preview, self = "stretch", fit = "cover",
                        enter = { opacity = 0 }, animate = { opacity = style.soft } }
      or Column { self = "stretch", gap = 14, justify = "center", align = "center",
                  spinner { id = "login-hero:loading", size = 56 },
                  ui.text(themes.value and "Drawing it…" or "Looking for themes…", { color = style.on_variant }) },
  }
  local narrow = w < 520
  return Column {
    gap = 12, self = "center", align = "stretch",
    picture,
    Row { align = "center", gap = 8,
          pill { id = "login-hero:status", icon = status[1], text = not narrow and status[2] or nil,
                 leading = busy and spinner { id = "login-hero:busy", size = 22, contained = false,
                                                 color = style.on_secondary_container } or nil,
                 background = (trying or dirty or busy) and style.secondary_container or style.container,
                 color = (trying or dirty or busy) and style.on_secondary_container or style.on_surface },
          pill { id = "login-hero:name", icon = "brush", text = theme_title(name), background = style.container,
                 max_width = math.max(80, w - (narrow and 260 or 460)) },
          Spacer {},
          dirty and not busy and pill { id = "login-hero:revert", icon = icons.reset, text = not narrow and "Revert" or nil,
                                        background = style.container, on_click = revert } or nil,
          pill { id = "login-hero:try", icon = icons.play, text = not narrow and "Try it" or nil, background = style.container,
                 on_click = function()
                   exec.run("LOGIN_CONF=" .. quote(stage_conf) .. " login-theme test " .. quote(chosen))
                 end },
          pill { id = "login-hero:apply", icon = icons.check, text = "Apply",
                 background = dirty and style.primary or style.container,
                 color = dirty and style.on_primary or style.on_variant,
                 on_click = function() if dirty and not busy then apply() end end } },
  }
end

-- The installed themes as cards: the chosen one filled and ringed; the
-- one under the pointer tried on in the hero, and named in the subtitle.
local function themes_pane()
  local list = themes.value or {}
  local chosen = login_value("theme", "callia")
  local inner = page_width() - 40
  local gap = 10
  local cols, cell_w = ui.cells(#list, inner, 180, 360, gap)
  local thumb_h = math.floor((cell_w - 16) * 0.625)
  local cells = {}
  for _, t in ipairs(list) do
    local on = t.name == chosen
    local ink = on and style.on_secondary_container or style.on_surface
    local preview = previews[t.name] and previews[t.name].value
    cells[#cells + 1] = Column {
      id = "theme:" .. t.name, width = cell_w, padding = 8, gap = 8, radius = style.round(23), cursor = "pointer",
      background = on and style.secondary_container or style.container_high, ring = on and 2.5 or 0,
      hovered = { background = style.hover(on and style.secondary_container or style.container_high, ink) },
      pressed = style.squeeze(23), animate = { background = style.soft, ring = style.soft, scale = style.quick, radius = style.quick },
      on_hover = function(inside)
        if inside then login_hover.value = t.name
        elseif login_hover.value == t.name then login_hover.value = nil end
      end,
      on_click = function() login_set("theme", t.name) end,
      Box { height = thumb_h, radius = style.round(16), clip = true, background = style.container,
            justify = "center", align = "center",
            preview and Image { preview, self = "stretch", fit = "cover", enter = { opacity = 0 },
                                animate = { opacity = style.soft } }
              or Icon { icons.login, size = 24, color = style.on_variant } },
      Row { padding = { 0, 6, 4, 6 }, gap = 6, align = "center",
            ui.text(t.title, { size = 14, weight = "bold", round = 100, color = ink }),
            Spacer {},
            problems[t.name] and problems[t.name].value and Icon { icons.warning, size = 16, color = style.danger } or nil },
    }
  end
  local hovered = login_hover.value
  local title, about = theme_title(hovered or chosen)
  local said = (about and about ~= "") and (title .. ": " .. about) or title
  if not hovered and themes.value then said = said .. " · " .. #list .. (#list == 1 and " theme" or " themes") end
  return ui.pane {
    id = "themes-pane", width = page_width(), title = "Themes", icon = "brush", shape = "flower", subtitle = said,
    #cells > 0 and grid_of(cells, cols, gap)
      or ui.text(themes.value and "No themes in " .. login.themes or "Looking for themes…", { color = style.on_variant }),
  }
end

local function login_page()
  return {
    -- Why Apply didn't (Apply is on the hero, which says it's applying).
    function()
      local problem = applying.value ~= "busy" and applying.value
      if not problem then return nil end
      return Row {
        id = "apply", gap = 12, padding = { 12, 16 }, radius = style.round(20), background = style.danger_container,
        enter = { opacity = 0, translate_y = -6 }, animate = { opacity = style.soft, translate_y = style.quick },
        Icon { icons.warning, size = 20, color = style.on_danger_container },
        ui.text(problem, { size = 13, grow = 1, wrap = true, max_width = page_width() - 80,
                           color = style.on_danger_container }),
      }
    end,
    login_hero,
    -- What --check found wrong with the chosen theme, only when it found something.
    function()
      local said = problems[login_value("theme", "callia")]
      said = said and said.value
      if not said then return nil end
      return Row { gap = 12, padding = { 12, 16 }, radius = style.round(20), background = style.danger_container,
                   Icon { icons.warning, size = 20, color = style.on_danger_container },
                   ui.text(said[1], { size = 13, grow = 1, wrap = true, max_width = page_width() - 80,
                                      color = style.on_danger_container }) }
    end,
    themes_pane,
    -- The chosen theme's options, a section for each of theme.conf's.
    function()
      local name = login_value("theme", "callia")
      local f = themes.value and theme_files[name] -- themes: built again once they're found.
      if not f then return Box { height = 0 } end
      local column = { gap = 22, align = "stretch" }
      for _, section in ipairs(theme_options(f.defaults.value)) do
        local s = { section.name ~= "" and label(section.name) or "Options" }
        for _, item in ipairs(section.items) do s[#s + 1] = option_row(name, section.name, item) end
        column[#column + 1] = ui.section(s)
      end
      return Column(column)
    end,
    ui.section { "Who and how", icon = "person_pin",
      switch_row { id = "list-users", title = "Show the users", icon = icons.users,
                   subtitle = function(on) return on and "To choose from" or "A name is typed in instead" end,
                   keys = "[login] list_users",
                   on = function() return login_value("list_users", true) end,
                   set = function(on) login_set("list_users", tostring(on)) end },
      function()
        local hidden = {}
        for name in login_value("hide_users", ""):gmatch("[^,%s]+") do hidden[name] = true end
        local list = { gap = 2, align = "stretch" }
        for _, u in ipairs(users.value) do
          list[#list + 1] = ui.row {
            id = "user:" .. u.name, title = u.real ~= "" and u.real or u.name, leading = icons.account,
            subtitle = hidden[u.name] and "Hidden" or (u.real ~= "" and u.name or "Shown"),
            trailing = ui.switch { id = "user:" .. u.name .. ":switch", on = not hidden[u.name],
              on_change = function(on)
                hidden[u.name] = not on or nil
                local names = {}
                for _, other in ipairs(users.value) do
                  if hidden[other.name] then names[#names + 1] = other.name end
                end
                login_set("hide_users", #names > 0 and table.concat(names, ",") or nil)
              end },
          }
        end
        return Column(list)
      end,
      function()
        local options = { { "", "Last used" } }
        for _, s in ipairs(sessions.value) do options[#options + 1] = { s.id, s.name } end
        local now = login_value("session", "")
        local shown = "Last used"
        for _, o in ipairs(options) do if o[1] == now then shown = o[2] end end
        return ui.row {
          id = "session", title = "Session", leading = icons.session,
          subtitle = "Started for someone without a last one",
          trailing = menu_button("session", shown, options,
                                 function(v) login_set("session", v ~= "" and v or nil) end),
        }
      end,
      switch_row { id = "autologin", title = "Log in automatically", icon = icons.login,
                   subtitle = function(on)
                     return on and ("As " .. me .. " into " .. session_default() .. ", when the computer starts")
                                or "When the computer starts, without the password"
                   end,
                   on = autologin_on,
                   set = function(on) autologin.value = on end },
      choice_row { id = "numlock", title = "Num Lock", icon = icons.keyboard, keys = "[login] numlock",
                   options = { { "true", "On" }, { "false", "Off" }, { "", "As it is" } },
                   value = function() return login_value("numlock", "") end,
                   set = function(v) login_set("numlock", v ~= "" and v or nil) end },
    },
    ui.section { "You", icon = "account_circle",
      switch_row { id = "share", title = "Your wallpaper and colours", icon = icons.wallpaper,
                   subtitle = "On the login screen when you're chosen (no password needed)",
                   on = function() return get("callia", "login", "share", true) end,
                   set = function(on) set("callia", "login", "share", tostring(on)) end },
      (function()
        local shown, serial = state(nil), 0
        -- A copy of the avatar to show: a picture's path is read once.
        local function refresh()
          if not read_file(mine .. "/avatar.png") then shown.value = nil return end
          serial = serial + 1
          local copy = login_cache .. "/avatar-" .. serial .. ".png"
          os.execute("mkdir -p " .. quote(login_cache) .. " && cp -- " .. quote(mine .. "/avatar.png") .. " " .. quote(copy))
          if shown.value then os.remove(shown.value) end
          shown.value = copy
        end
        refresh()
        return function()
          local avatar = shown.value
          return ui.row {
            id = "avatar", title = "Your picture", subtitle = "Beside your name",
            leading = avatar and Image { avatar, width = 36, height = 36, fit = "cover", radius = style.round(18) }
                      or icons.account,
            trailing = Row {
              gap = 6,
              ui.button { "Choose", icon = icons.image, on_click = function()
                pick_picture("Choose your picture", function(path)
                  share_copy(path, mine .. "/avatar.png", refresh)
                end)
              end },
              -- Last: a nil child ends the list.
              -- Asks once: the first click turns it into the question.
              avatar and ui.button { removing_avatar.value and "Remove it?" or "Remove",
                                     kind = removing_avatar.value and "danger" or "text", id = "avatar:remove",
                                     on_click = function()
                if not removing_avatar.value then
                  removing_avatar.value = true
                  callia.after(4, function() removing_avatar.value = false end)
                  return
                end
                removing_avatar.value = false
                os.remove(mine .. "/avatar.png")
                refresh()
              end } or nil,
            },
          }
        end
      end)(),
    },
  }
end

local function about()
  return {
    ui.section { "callia " .. callia.version, icon = "info",
      ui.row {
        id = "conf", title = "callia.conf", leading = icons.file,
        subtitle = "The look, the bar and notifications, as a file",
        trailing = ui.button { "Open", kind = "text",
                               on_click = function() exec.run("xdg-open " .. quote(paths.callia)) end },
      },
      ui.row {
        id = "folder", title = "Components", leading = icons.folder,
        subtitle = "Save a file there and callia runs it again",
        trailing = ui.button { "Open", kind = "text",
                               on_click = function() exec.run("xdg-open " .. quote(callia.directory)) end },
      },
    },
  }
end

local pages = {
  { "appearance", "Appearance", icons.appearance, appearance },
  { "animation", "Animation", icons.motion, animation_page },
  { "bar", "Bar", icons.bar, bar },
  { "dock", "Dock", icons.dock, dock_page },
  { "notifications", "Notifications", icons.notifications, notifications_page },
  { "wallpaper", "Wallpaper", icons.wallpaper, wallpaper_page },
  { "windows", "Windows", icons.windows, windows },
  { "displays", "Displays", "monitor", displays_page },
  { "input", "Input", icons.keyboard, input_page },
  { "keys", "Keys", "keyboard_command_key", keys_page },
  { "rules", "Window rules", "rule", rules_page },
  { "sound", "Sound", icons.sound, sound_page },
  { "date", "Date and time", "schedule", date_page },
  { "idle", "Idle", "bedtime", idle_page },
  { "defaults", "Default apps", "apps", default_apps_page },
  { "screenshots", "Screenshots", icons.screenshots, screenshots },
  { "devices", "Devices", icons.devices, devices },
  { "login", "Login screen", icons.login, login_page },
  { "about", "About", icons.about, about },
}

-- What the panes, heroes and tiles are called, for search: they aren't rows.
local landmarks = {
  appearance = { { "Colours", "colours-pane", "Dark, light, auto; the scheme's variant", "[style] mode" },
                 { "Dark mode", "colours-pane", nil, "[style] mode [style] dark" },
                 { "Light mode", "colours-pane", nil, "[style] mode [style] light" },
                 { "Scheme variant", "colours-pane", "Tonal spot, vibrant, expressive, neutral, monochrome", "[colors] variant" },
                 { "Frosted glass", "feature:glass", "The wallpaper behind the bar and panels, blurred and tinted", "[style] glass" },
                 { "Glass", "feature:glass", "Its tint and blur, while frosted glass is on" },
                 { "Reduced motion", "feature:reduced", "Fades instead of movement, no waves or springs" } },
  wallpaper = { { "Wallpaper", "hero", "Choose one; the next in the folder" },
                { "Transition", "transition-pane", "How the next wallpaper comes in" },
                { "Transition length", "transition-pane" },
                { "Picker style", "picker-pane", "Accordion, wall, depth or sand (Super+W)" } },
  login = { { "Login theme", "themes-pane", "The installed themes, tried on while hovered" },
            { "Apply the login screen", "login-hero" } },
}

-- Each page built once: its rows are bindings of their own, indexed as
-- they're made.
local built = {}
for _, page in ipairs(pages) do
  index_page = page[1]
  index_add(page[2], nil)
  for _, l in ipairs(landmarks[page[1]] or {}) do index_add(l[1], l[2], l[3], l[4]) end
  local column = { padding = { 4, 28, 28, 28 }, gap = 22, align = "stretch" }
  for _, section in ipairs(page[4]()) do column[#column + 1] = section end
  built[page[1]] = Column(column)
end
index_page = nil
ui.section = plain_section

current = callia.keep("page", "appearance")
animation_showing = function() return current.value == "animation" end
wallpaper_showing = function() return current.value == "wallpaper" end

local query = state("")
local function title_of_page(id) for _, page in ipairs(pages) do if page[1] == id then return page[2] end end return id end

-- Whether what's typed names one of keys ("[bar] style [bar] edge"):
-- "edge", "bar edge", "[bar] edge", "bar.edge" or "bar_edge" for [bar] edge.
-- The matching ones, "[bar] edge", or nil.
local function keys_match(keys, q)
  q = q:gsub("^%s+", ""):gsub("%s+$", ""):gsub("[%[%]]", ""):gsub("[%s%.]+", " ")
  if q == "" then return nil end
  local matched = {}
  for section, key in keys:lower():gmatch("%[([^%]]+)%] (%S+)") do
    local whole = section .. " " .. key
    if key:find(q, 1, true) or whole:find(q, 1, true) or (section .. "_" .. key):find(q, 1, true) then
      matched[#matched + 1] = "[" .. section .. "] " .. key
    end
  end
  return #matched > 0 and table.concat(matched, ", ") or nil
end

-- The index's entries for what's typed: titles that start with it first,
-- then titles that hold it, then subtitles and config keys, then page names.
local function results()
  local q = query.value:lower():gsub("^%s+", ""):gsub("%s+$", "")
  if q == "" then return {} end
  local found = {}
  for i, e in ipairs(index) do
    local title = e.title:lower()
    local rank = title:sub(1, #q) == q and 0 or title:find(q, 1, true) and 1
      or (e.subtitle and e.subtitle:lower():find(q, 1, true)) and 2
      or (e.keys and keys_match(e.keys, q)) and 2
      or title_of_page(e.page):lower():find(q, 1, true) and 3 or nil
    if rank then found[#found + 1] = { e = e, rank = rank, at = i } end
  end
  table.sort(found, function(a, b) if a.rank ~= b.rank then return a.rank < b.rank end return a.at < b.at end)
  local list, seen = {}, {}
  for _, f in ipairs(found) do
    local key = f.e.page .. "\0" .. f.e.title
    if not seen[key] and #list < 40 then seen[key] = true list[#list + 1] = f.e end
  end
  return list
end

local function go_to(e)
  query.value = ""
  current.value = e.page
  if e.fold then ui.fold(e.fold, true) end
  if e.id then
    flash.value = e.id
    callia.show(e.id)
    callia.after(1.6, function() if flash.value == e.id then flash.value = nil end end)
  end
end

local function fold_button()
  return ui.icon_button { rail_mode() and "menu" or "menu_open", id = "sidebar:fold", size = 40,
                          on_click = function() folded.value = not folded.value end }
end

local function sidebar()
  return function()
    if rail_mode() then
      local items = {}
      for _, page in ipairs(pages) do items[#items + 1] = { page[1], page[3], page[2] } end
      return Scroll { id = "sidebar:scroll", width = 88, fade = style.edge_fade, self = "stretch",
        Box { padding = { 0, 4 }, ui.rail { id = "sidebar", items = items, value = query.value == "" and current.value or nil,
                  top = (screen.width or 880) >= 1100 and fold_button() or nil,
                  on_change = function(v) query.value = "" current.value = v end } } }
    end
    local entries = { width = 220, padding = { 20, 12 }, gap = 2, align = "stretch" }
    entries[#entries + 1] = Row { padding = { 0, 8, 14, 16 }, align = "center",
                                  ui.text("Settings", { size = 22, weight = "bold" }), Spacer {}, fold_button() }
    for _, page in ipairs(pages) do
      local id = page[1]
      entries[#entries + 1] = ui.nav { page[3], page[2], id = "nav:" .. id,
                                       selected = query.value == "" and current.value == id,
                                       on_click = function() query.value = "" current.value = id end }
    end
    return Scroll { id = "sidebar:scroll", width = 220, fade = style.edge_fade, self = "stretch", Column(entries) }
  end
end

-- The search field, in every page's header.
local function search_field()
  local width = math.floor(math.max(160, math.min(300, page_width() - 420)))
  return ui.search { id = "search", width = width, height = 40, value = query.value,
                     placeholder = width >= 220 and "Search settings (Ctrl+F)" or "Search",
                     on_change = function(text) query.value = text end,
                     on_submit = function() local r = results() if r[1] then go_to(r[1]) end end }
end

-- The file a page's settings are in, for the header's Config file.
local files_of = { windows = paths.livia, input = paths.livia, displays = paths.livia, keys = paths.livia, rules = paths.livia,
                   idle = paths.livia, screenshots = paths.shot, login = login.conf,
                   defaults = (os.getenv("XDG_CONFIG_HOME") or (os.getenv("HOME") .. "/.config")) .. "/mimeapps.list",
                   sound = false } -- Sound is the sound server's, no file.
local function page_file(id)
  if files_of[id] == false then return nil end
  return files_of[id] or paths.callia
end

local title_of, icon_of = {}, {}
for _, page in ipairs(pages) do title_of[page[1]], icon_of[page[1]] = page[2], page[3] end

-- CALLIA_SETTINGS_PAGE=bar callia app settings opens on that page (the launcher does).
local asked = os.getenv("CALLIA_SETTINGS_PAGE")
if os.getenv("CALLIA_SETTINGS_RULE") then asked = "rules" end
if asked and title_of[asked] then current.value = asked end

return Window {
  title = "Settings",
  app_id = "callia.settings",
  size = { 880, 660 },
  min_size = { 680, 460 },
  -- Tab and Shift+Tab move through the controls; Return or Space clicks.
  on_key = (function()
    local shortcuts = ui.keys { ["ctrl+q"] = callia.quit, ["ctrl+w"] = callia.quit,
                     ["ctrl+f"] = function() callia.focus("search:input") end,
                     ["Escape"] = function()
                       if picking.value then picking.value = nil
                       elseif query.value ~= "" then query.value = ""
                       else return false end
                     end }
    -- A binding being recorded takes the keys first.
    return function(key, mods, text)
      if keys_record(key, mods) then return true end
      return shortcuts(key, mods, text)
    end
  end)(),

  Box { self = "stretch",
  Row {
    self = "stretch", background = style.window, align = "stretch", padding = { 12, 12, 12, 0 },
    sidebar(),
    function()
      -- While searching, the results in the page's place.
      if query.value ~= "" then
        local list = results()
        local rows = { padding = { 4, 28, 28, 28 }, gap = 2, align = "stretch" }
        for i, e in ipairs(list) do
          rows[#rows + 1] = ui.row {
            id = "result:" .. i .. ":" .. e.page .. ":" .. e.title, title = e.title, leading = icon_of[e.page],
            subtitle = title_of[e.page] .. ((e.keys and keys_match(e.keys, query.value:lower()))
                                              and (" · " .. keys_match(e.keys, query.value:lower()))
                                            or e.subtitle and (" · " .. e.subtitle) or ""),
            selected = i == 1, on_click = function() go_to(e) end,
            trailing = Icon { icons.chevron, size = 18, color = style.on_variant },
          }
        end
        if #list == 0 then
          rows[#rows + 1] = ui.empty { icon = "search_off", title = "Nothing called that",
                                       text = "Try another word: a setting's name, or what it does" }
        end
        return Column {
          id = "page:search", grow = 1, align = "stretch",
          background = style.tone(0.03), radius = style.round(24),
          enter = { opacity = 0, translate_y = 8 },
          animate = { opacity = style.soft, translate_y = style.quick },
          Row { padding = { 20, 20, 10, 28 }, align = "center", gap = 12,
                ui.text(#list == 0 and "No results" or (#list .. (#list == 1 and " result" or " results")),
                        { size = 24, weight = "bold" }),
                Spacer {},
                page_width() >= 560 and ui.text("Enter opens the first", { size = 13, color = style.on_variant }) or nil,
                search_field() },
          Scroll { id = "scroll:search", grow = 1, height = 0, fade = style.edge_fade, Column(rows) },
        }
      end
      local id = current.value
      if not built[id] then id = "appearance" end
      -- The card stays; what's in it changes: the old page fades out where
      -- it was while the new one fades in rising 24 px.
      return Column {
        id = "page", grow = 1, align = "stretch", clip = true,
        background = style.tone(0.03), radius = style.round(24),
        Column {
        id = "page:" .. id, grow = 1, align = "stretch",
        enter = { opacity = 0, translate_y = 24 }, exit = { opacity = 0 },
        animate = { opacity = style.fade, translate_y = style.slide },
        -- The header: the page's title, and a toolbar for what's behind it all.
        Row { padding = { 20, 20, 10, 28 }, align = "center", gap = 12,
              ui.text(title_of[id], { size = 24, weight = "bold" }),
              Spacer {},
              search_field(),
              ui.toolbar {
                not page_file(id) and Spacer { width = 0 } or page_width() >= 640
                  and ui.button { "Config file", icon = icons.file, kind = "text", size = "small",
                                  on_click = function() exec.run("xdg-open " .. quote(page_file(id))) end }
                  or ui.icon_button { icons.file, id = "header:file", size = 32,
                                      on_click = function() exec.run("xdg-open " .. quote(page_file(id))) end },
                ui.icon_button { icons.folder, id = "header:folder", size = 32,
                                 on_click = function() exec.run("xdg-open " .. quote(callia.directory)) end },
              } },
        Scroll { id = "scroll:" .. id, grow = 1, height = 0, fade = style.edge_fade, built[id] },
      } }
    end,
    -- The side sheet: its slot's width animates and clips, the sheet keeps
    -- its width pinned to the right, so it slides in rather than reflowing.
    function()
      local key = picking.value
      local width = sheet_width()
      local body = key and (sheets[key] or font_sheet)(key)
      local column
      if body then
        column = {
          id = "sheet:" .. key, width = width, self = "stretch", padding = { 16, 16, 16, 20 }, gap = 12,
          align = "stretch", radius = style.round(24), background = style.container_low,
          enter = { opacity = 0, translate_x = 24 }, exit = { opacity = 0 },
          animate = { opacity = style.fade, translate_x = style.slide },
          Row { align = "center", gap = 8,
                Column { grow = 1, width = 0, gap = 2, align = "start",
                         ui.text(body.title, { size = 20, weight = "bold", round = 100 }),
                         (body.subtitle or "") ~= "" and ui.text(body.subtitle, { size = 13, color = style.on_variant }) or nil },
                ui.icon_button { "close", id = "sheet:close", on_click = function() picking.value = nil end } },
        }
        -- Every part the sheet has, the ones it left out (nil) skipped.
        local last = 0
        for k in pairs(body) do if math.type(k) == "integer" and k > last then last = k end end
        for i = 1, last do
          if body[i] then column[#column + 1] = body[i] end
        end
      end
      return Box {
        id = "sheet-slot", width = key and width + 12 or 0, self = "stretch", clip = true, justify = "end",
        animate = { width = style.slide },
        column and Column(column) or nil,
      }
    end,
  },
  toasts.view { id = "toast" },
  },
}
