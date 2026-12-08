-- The desktop's menu, a right-click on the wallpaper or a widget:
-- local deskmenu = require "deskmenu". At the top of the component:
--
--   local menu = deskmenu.new()
--
-- then, in what's right-clicked, on_click calls menu.show(button) and a
-- child is menu.popup(where), where = { output, g } (screen.name and the
-- layout's grid, read in the build).
--
-- At its top, a strip of wallpapers (a click sets one, the last opens the
-- picker); then Colours & themes, Presets (once one is saved), Edit desktop, New widget, Settings. The
-- two with a › open a page inside it, Back returning.

local ui = require "ui"
local conf = require "conf"
local presets = require "presets"
local widgets = require "widgets"
local layout = require "layout"

local deskmenu = {}

local THUMB_W, THUMB_H = 92, 58
local WIDTH = 312
local HEIGHT = 262 -- The first page: the strip, four rows and a divider,
local ROW = 46     -- and one row more with Presets in it.

-- The wallpapers the strip shows: the current one, then those after it.
local function strip()
  local list = wallpaper.list()
  local at = 1
  for i, w in ipairs(list) do
    if w.path == wallpaper.path then at = i end
  end
  local shown = {}
  for i = 0, math.min(#list, 3) - 1 do shown[#shown + 1] = list[(at - 1 + i) % #list + 1] end
  return shown
end

function deskmenu.new()
  -- Kept when the component runs again (a mode chosen here does that).
  local m = { open = callia.keep("deskmenu.open", false), page = callia.keep("deskmenu.page", "main") }

  function m.show(button)
    if button ~= "right" then return false end
    m.page.value = "main"
    m.open.value = true
    return true
  end
  local function close() m.open.value = false end

  local function row(t)
    return Row {
      id = "dm:" .. t.id, height = 44, gap = 12, padding = { 0, 12, 0, 12 }, align = "center", self = "stretch",
      radius = style.round(12), cursor = "pointer", background = style.clear,
      hovered = { background = style.hover(style.container, style.on_surface) },
      enter = style.stagger_from, animate = style.stagger(math.min(t.n or 1, 8), { background = style.soft }),
      on_click = t.on_click,
      t.icon and Box { width = 30, height = 30, radius = style.round(15), justify = "center", align = "center",
                       background = t.selected and style.primary or style.container_high,
                       Icon { t.icon, size = 18, fill = t.selected and 1 or 0,
                              color = t.selected and style.on_primary or style.on_variant } } or false,
      ui.text(t[1], { size = 14, grow = 1, weight = t.selected and "semibold" or nil }),
      t.more and Icon { "chevron_right", size = 20, color = style.on_variant } or false,
      t.trailing or false,
    }
  end

  local function thumbs()
    local tiles = { gap = 6, padding = { 0, 4, 6, 4 } }
    for i, w in ipairs(strip()) do
      local current = w.path == wallpaper.path
      local thumb = wallpaper.thumbnail(w.path)
      tiles[#tiles + 1] = Box {
        id = "dm:wall:" .. w.path, width = i == 1 and THUMB_W + 8 or THUMB_W - 20, height = THUMB_H,
        radius = style.round(12), clip = true, cursor = "pointer", background = style.container_high,
        border = current and 2 or 0, border_color = style.primary,
        hovered = { scale = 1.04 }, pressed = { scale = 0.96 }, animate = { scale = style.quick },
        on_click = function() if not current then wallpaper.set(w.path) end close() end,
        thumb and Image { thumb, self = "stretch", fit = "cover", enter = { opacity = 0 },
                          animate = { opacity = style.soft } } or false,
        current and Box { self = "end", width = 20, height = 20, radius = style.round(10), translate_x = -5,
                          translate_y = -5, background = style.primary, justify = "center", align = "center",
                          Icon { "check", size = 14, color = style.on_primary } } or false,
      }
    end
    tiles[#tiles + 1] = Box {
      id = "dm:wall:more", width = 0, grow = 1, height = THUMB_H, radius = style.round(12), cursor = "pointer",
      background = style.container_high, justify = "center", align = "center",
      hovered = { background = style.hover(style.container_high, style.on_surface) },
      on_click = function() close() callia.send("wallpapers", "show") end,
      Icon { "photo_library", size = 20, color = style.on_variant },
    }
    return Row(tiles)
  end

  local function back(title)
    return Row { id = "dm:back", gap = 4, align = "center", height = 40, radius = style.round(12), cursor = "pointer",
      hovered = { background = style.hover(style.container, style.on_surface) },
      on_click = function() m.page.value = "main" end,
      Box { width = 32, height = 32, justify = "center", align = "center",
            Icon { "arrow_back", size = 20, color = style.on_surface } },
      ui.text(title, { size = 14, weight = "semibold", grow = 1 }) }
  end

  local pages = {}

  function pages.main(where)
    return {
      thumbs(),
      row { "Colours & themes", id = "colours", icon = "palette", more = true, n = 1,
            on_click = function() m.page.value = "colours" end },
      #presets.list() > 0 and row { "Presets", id = "presets", icon = "bookmarks", more = true, n = 1,
                                    on_click = function() m.page.value = "presets" end } or false,
      row { "Edit desktop", id = "edit", icon = "edit", n = 2,
            on_click = function() close() callia.send("editor", "show") end },
      row { "New widget", id = "new", icon = "add", more = true, n = 3,
            on_click = function() m.page.value = "new" end },
      Box { height = 9, self = "stretch", align = "center",
            Box { height = 1, self = "stretch", background = style.outline } },
      row { "Settings", id = "settings", icon = "settings", n = 4,
            on_click = function() close() apps.run("callia app settings") end },
    }
  end

  function pages.colours()
    local mode = conf.get("style", "mode", "dark")
    local glass = conf.get("style", "glass", true)
    local list = { back("Colours & themes") }
    for i, o in ipairs { { "dark", "Dark", "dark_mode" }, { "light", "Light", "light_mode" },
                         { "auto", "Sunrise to sunset", "brightness_6" } } do
      list[#list + 1] = row { o[2], id = "mode:" .. o[1], icon = o[3], selected = mode == o[1], n = i,
                              on_click = function() conf.set(conf.path, "style", "mode", o[1]) end }
    end
    list[#list + 1] = row { "Frosted glass", id = "glass", icon = "blur_on", n = 4,
      trailing = ui.switch { id = "dm:glass-switch", on = glass,
                             on_change = function(on) conf.set(conf.path, "style", "glass", tostring(on)) end },
      on_click = function() conf.set(conf.path, "style", "glass", tostring(not glass)) end }
    list[#list + 1] = row { "More in the editor", id = "style", icon = "tune", n = 5,
                            on_click = function() close() callia.send("editor", "show", "style") end }
    return list
  end

  -- The presets saved in the editor: as many as the page holds, then the editor.
  function pages.presets()
    local list = { back("Presets") }
    local saved = presets.list()
    for i, p in ipairs(saved) do
      if i > 4 then break end
      list[#list + 1] = row { p.name, id = "preset:" .. p.name, icon = "bookmark", n = i,
                              selected = presets.matches(p.look),
                              on_click = function() presets.apply(p.name) end }
    end
    list[#list + 1] = row { #saved > 4 and "All of them in the editor" or "Save one in the editor", id = "style",
                            icon = "tune", n = math.min(#saved, 4) + 1,
                            on_click = function() close() callia.send("editor", "show", "style") end }
    return list
  end

  function pages.new(where)
    local list = { back("New widget") }
    for i, name in ipairs(widgets.order) do
      local k = widgets.kinds[name]
      list[#list + 1] = row { k.title, id = "new:" .. name, icon = k.icon, n = i,
        trailing = ui.text(k.sizes[1]:gsub("x", " × "), { size = 12, color = style.on_variant }),
        on_click = function()
          close()
          if where.g and where.output then layout.add(where.output, where.g, name) end
        end }
    end
    return list
  end

  function m.popup(where)
    return function()
      if not m.open.value then return nil end
      local page = m.page.value
      local body = (pages[page] or pages.main)(where)
      -- The others at least as high as the first, so it doesn't jump smaller.
      body.id, body.gap, body.align = "dm:page:" .. page, 2, "stretch"
      if page ~= "main" then body.min_height = HEIGHT + (#presets.list() > 0 and ROW or 0) end
      body.enter = { opacity = 0, translate_x = page == "main" and -16 or 16 }
      body.animate = { opacity = style.fade, translate_x = style.quick }
      return Popup {
        place = "pointer", on_close = close, min_width = WIDTH, max_width = WIDTH, padding = { 12, 8, 8, 8 }, gap = 2,
        radius = style.round(22), background = style.container, shadow = style.shadow_high, clip = true,
        enter = style.animation.opening and { opacity = 0, scale = 0.9 } or { opacity = 0 },
        exit = { opacity = 0, scale = 0.95 },
        animate = { opacity = ease { duration = 0.14, curve = "out" }, scale = style.quick },
        Column(body),
      }
    end
  end

  return m
end

return deskmenu
