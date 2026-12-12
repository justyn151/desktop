-- The wallpaper, on every output, under the windows: `callia-picker app
-- wallpaper`, kept running by callia-wallpaper.service. It draws what the
-- picker sets while picker.conf's [wallpaper] backend is callia (the
-- default), and ends when that's plasma or skwd.
--
-- A change plays one of lib/transitions.lua's, as [wallpaper] transition
-- says: its name (pencil, ink, vortex...), a family (subject, depth, simple
-- or sand: another of it each time) or random (the default). [wallpaper]
-- length is how long, in seconds, or own.
--
-- A video plays, muted and over and over. It stops while a maximized or
-- fullscreen window hides it ([wallpaper] pause = covered, the default; or
-- never), and with pause_on_battery on battery too, its still in its place.
--
-- With [wallpaper] displays = separate, each display can have its own.
--
-- It takes no clicks, so the desktop under it keeps its right-click menu.

local wallshow = require "wallshow" -- The picture, and the change from the last one.
local conf = require "conf"
local power = require "power"

local function end_unless_ours()
  if wallpaper.backend ~= "callia" then callia.after(0.02, callia.quit) end
end
end_unless_ours()
callia.on_change(function() return wallpaper.backend end, end_unless_ours)

local saving = conf.get("wallpaper", "pause_on_battery", false)

return Layer {
  -- Not "background": KWin has Plasma's desktop on that level too, and a click
  -- on the desktop would raise it over this one.
  layer = "bottom",
  anchor = "fill",
  exclusive = -1, -- Under the panels too.
  output = "all",
  input = false,
  cover = conf.get("wallpaper", "pause", "covered") ~= "never",
  namespace = "callia-wallpaper",
  visible = function() return wallpaper.backend == "callia" and wallpaper.image ~= nil end,

  Box {
    self = "stretch",
    function() return wallshow.layers { still = saving and power.on_battery() } end,
  },
}
