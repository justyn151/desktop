-- The desktop's widgets (1.7): over the wallpaper, under the windows, on
-- a grid of cells that follows the output, as desktop.conf keeps them
-- (lib/layout.lua; the kinds are in lib/widgets.lua). The editor
-- (shell/editor.lua: Super + Shift + E, `callia msg desktop edit`, the
-- dashboard's widgets button, or the desktop's menu) arranges them.
--
-- The surface is only as big as the box the widgets take, a pixel on an
-- output without any, and gone with none anywhere. A right-click on a
-- widget opens the desktop's menu, as one on the wallpaper does.

local layout = require "layout"
local deskmenu = require "deskmenu"

local menu = deskmenu.new()
layout.uses(true)

-- The editor is its own component; these are the names the binding and
-- the dashboard know.
callia.on_message(function(what, ...)
  if what == "edit" then callia.send("editor", "toggle", ...)
  elseif what == "show" then callia.send("editor", "show", ...)
  elseif what == "done" or what == "hide" then callia.send("editor", "hide") end
end)

local function grid() return layout.grid(screen.width, screen.height) end

-- The box the widgets take on this output.
local function bounds()
  local g = grid()
  if not g then return nil end
  local items = layout.on_output(layout.items(), screen.name or "")
  if #items == 0 then return { x = 0, y = 0, w = 1, h = 1, none = true } end
  local x0, y0, x1, y1 = math.huge, math.huge, 0, 0
  for _, item in ipairs(items) do
    local x, y, w, h = layout.rect(g, item)
    x0, y0, x1, y1 = math.min(x0, x), math.min(y0, y), math.max(x1, x + w), math.max(y1, y + h)
  end
  return { x = math.floor(x0), y = math.floor(y0), w = math.ceil(x1 - x0), h = math.ceil(y1 - y0) }
end

local function view()
  local g = grid()
  local b = bounds()
  if not g or not b or b.none then return nil end
  local output = screen.name or ""
  local layers = { self = "stretch", on_click = menu.show, cursor = "default" }
  for _, item in ipairs(layout.on_output(layout.items(), output)) do
    local x, y, w, h = layout.rect(g, item)
    -- Each by its own id: the menu coming and going mustn't shift them.
    layers[#layers + 1] = Box {
      id = "place:" .. item.id, self = "stretch", padding = { y - b.y, 0, 0, x - b.x },
      layout.card { g = g, item = item, w = w, h = h },
    }
  end
  layers[#layers + 1] = menu.popup { output = output, g = g }
  return Box(layers)
end

return Layer {
  layer = "bottom",
  output = "all",
  exclusive = 0, -- Clear of the bars.
  namespace = "callia-desktop",
  -- Decided once for every output (screen is nil here): while any has widgets.
  visible = function() return #layout.items() > 0 end,
  anchor = { "top", "left" },
  margin = function()
    local b = bounds()
    return b and { b.y, 0, 0, b.x } or 0
  end,
  width = function()
    local b = bounds()
    return b and b.w or 1
  end,
  height = function()
    local b = bounds()
    return b and b.h or 1
  end,
  input = "shape",

  view,
}
