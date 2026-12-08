-- The wallpaper, on every output, under everything. callia keeps wall's
-- state and serves its control socket, so `wall --set FILE [--mode M]`,
-- `wall --get` and the browser (Super+W) change it as before; wall.conf
-- still gives the background color and turns the palette on.
--
-- Modes, as in wall.conf: fill (cover the output, cut to it), fit (all of
-- it, on the background), stretch, center (at its own size), solid (only
-- the background). A change draws the new one's lines over the old one,
-- then its subject, then spreads it outward in ink blots.
--
-- A right-click on it opens the desktop's menu (lib/deskmenu.lua):
-- wallpapers, colours, the editor, a new widget, Settings.

local layout = require "layout"
local deskmenu = require "deskmenu"
local menu = deskmenu.new() -- A right-click on the desktop.

local fits = { fill = "cover", fit = "contain", stretch = "fill", center = "center" }
local fade = 0.45     -- Seconds, between modes the transition can't draw.
local transition = 2.6 -- Seconds: lines sketched, the subject, then the blots.

-- What was there before a change, kept until the new one has taken over.
-- The image is decoded off the main thread: until it's ready the old one
-- stays.
local under = state(nil)
local done
callia.on_change(function() return (wallpaper.image or "") .. "|" .. wallpaper.mode end, function(_, before)
  local image, mode = before:match("^(.*)|([^|]*)$")
  under.value = image ~= "" and { image = image, mode = mode } or nil
  if done then done:stop() end
  done = callia.after(transition + 0.1, function() under.value = nil end)
end)

local function fills(mode) return mode == "fill" or mode == "stretch" end

local function picture(shown, old)
  -- The sketch-and-ink transition when both fill the screen and the map is
  -- ready; a fade otherwise.
  local ink = old and old.image ~= shown.image and fills(old.mode) and fills(shown.mode) and wallpaper.map
  return Image {
    shown.image, id = shown.mode .. ":" .. shown.image,
    fit = fits[shown.mode] or "cover",
    self = "stretch",
    previous = ink and old.image or nil,
    map = ink and wallpaper.map or nil,
    enter = old and (ink and { progress = 0 } or { opacity = 0 }) or nil,
    animate = ink and { progress = ease { duration = transition, curve = "in-out" } }
      or { opacity = ease { duration = fade, curve = "out" } },
  }
end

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
    function() return menu.popup { output = screen.name, g = layout.grid(screen.width, screen.height) }() end,
    function()
      local list = {}
      local old = under.value
      local ink = old and fills(old.mode) and fills(wallpaper.mode) and wallpaper.map
      -- The fade needs the old one drawn under; the transition draws it itself.
      if old and old.mode ~= "solid" and not ink then
        list[#list + 1] = picture({ image = old.image, mode = old.mode }, nil)
      end
      if wallpaper.image then
        list[#list + 1] = picture({ image = wallpaper.image, mode = wallpaper.mode }, old)
      end
      return list
    end,
  },
}
