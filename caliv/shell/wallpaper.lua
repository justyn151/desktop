-- The wallpaper, on every output, under everything. caliv keeps wall's
-- state and serves its control socket, so `wall --set FILE [--mode M]`,
-- `wall --get` and the browser (Super+W) change it as before; wall.conf
-- still gives the background color and turns the palette on.
--
-- Modes, as in wall.conf: fill (cover the output, cut to it), fit (all of
-- it, on the background), stretch, center (at its own size), solid (only
-- the background). A change fades over the old one.

local fits = { fill = "cover", fit = "contain", stretch = "fill", center = "center" }
local fade = 0.45 -- Seconds.

-- What was there before a change, kept whole under the new one while it
-- fades in.
local under = state(nil)
local done
caliv.on_change(function() return wallpaper.mode .. "|" .. (wallpaper.path or "") end, function(_, before)
  local mode, path = before:match("^([^|]*)|(.*)$")
  under.value = path ~= "" and { path = path, mode = mode } or nil
  if done then done:stop() end
  done = caliv.after(fade + 0.05, function() under.value = nil end)
end)

local function picture(shown, entering)
  return Image {
    shown.path, id = shown.mode .. ":" .. shown.path,
    fit = fits[shown.mode] or "cover",
    self = "stretch",
    enter = entering and { opacity = 0 } or nil,
    animate = entering and { opacity = ease { duration = fade, curve = "out" } } or nil,
  }
end

return Layer {
  layer = "background",
  anchor = "fill",
  exclusive = -1, -- Under the bar too.
  output = "all",
  input = false,
  namespace = "caliv-wallpaper",
  visible = function() return wallpaper.owned end,

  Box {
    background = function() return wallpaper.background end,
    function()
      local list = {}
      local old = under.value
      if old and old.path and old.mode ~= "solid" then list[#list + 1] = picture(old, false) end
      if wallpaper.path then list[#list + 1] = picture({ path = wallpaper.path, mode = wallpaper.mode }, true) end
      return list
    end,
  },
}
