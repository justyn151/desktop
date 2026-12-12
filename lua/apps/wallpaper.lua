-- The wallpaper, on every output, under the windows: `callia-picker app
-- wallpaper`, kept running by callia-wallpaper.service. It draws what the
-- picker sets while picker.conf's [wallpaper] backend is callia (the
-- default), and ends when that's skwd.
--
-- A change plays one of lib/transitions.lua's, as [wallpaper] transition
-- says: its name (pencil, ink, vortex...), a family (subject, depth, simple
-- or sand: another of it each time) or random (the default). [wallpaper]
-- length is how long, in seconds, or own.
--
-- It takes no clicks, so the desktop under it keeps its right-click menu.

local wallshow = require "wallshow" -- The picture, and the change from the last one.

local function end_unless_ours()
  if wallpaper.backend ~= "callia" then callia.after(0.02, callia.quit) end
end
end_unless_ours()
callia.on_change(function() return wallpaper.backend end, end_unless_ours)

return Layer {
  -- Not "background": KWin has Plasma's desktop on that level too, and a click
  -- on the desktop would raise it over this one.
  layer = "bottom",
  anchor = "fill",
  exclusive = -1, -- Under the panels too.
  output = "all",
  input = false,
  namespace = "callia-wallpaper",
  visible = function() return wallpaper.backend == "callia" and wallpaper.image ~= nil end,

  Box {
    self = "stretch",
    function() return wallshow.layers() end,
  },
}
