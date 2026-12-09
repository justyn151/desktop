-- The wallpaper, on every output, under everything. callia keeps wall's
-- state and serves its control socket, so `wall --set FILE [--mode M]`,
-- `wall --get` and the browser (Super+W) change it as before; wall.conf
-- still gives the background color and turns the palette on.
--
-- Modes, as in wall.conf: fill (cover the output, cut to it), fit (all of
-- it, on the background), stretch, center (at its own size), solid (only
-- the background). A change plays one of lib/transitions.lua's (ink,
-- dust, sketch, pencil and cutout from the subject; fade, wipe and ten
-- more simple ones), as [wallpaper] transition says, through
-- lib/wallshow.lua.
--
-- A right-click on it opens the desktop's menu (lib/deskmenu.lua):
-- wallpapers, colours, the editor, a new widget, Settings.

local layout = require "layout"
local deskmenu = require "deskmenu"
local menu = deskmenu.new() -- A right-click on the desktop.

local wallshow = require "wallshow" -- The picture, and the change from the last one.

return Layer {
  layer = "background",
  anchor = "fill",
  exclusive = -1, -- Under the bar too.
  output = "all",
  input = true, -- For the menu; a left click does nothing.
  namespace = "callia-wallpaper",
  visible = function() return wallpaper.owned end,

  Box {
    background = function() return wallpaper.background end,
    on_click = menu.show,
    cursor = "default", -- Clickable (the menu, by its right button), but nothing to point at.
    function() return menu.popup { output = screen.name, g = layout.grid(screen.width, screen.height) }() end,
    function() return wallshow.layers() end,
  },
}
