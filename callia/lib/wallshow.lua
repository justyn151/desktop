-- The wallpaper as drawn, with the change from the last one animated:
-- local wallshow = require "wallshow". shell/wallpaper.lua draws it on the
-- desktop, the editor's card draws it again in small, both the same way.
--
--   wallshow.layers { fit = "screen" }   the Images, old under new while
--                                        a change plays (fit: the mode's
--                                        own unless given)
--
-- How a change plays is callia.conf's [wallpaper] transition, each from
-- the new one's subject (rembg's cut-out, or the middle without it): ink
-- (its lines sketched, its subject, then blots), dust (the subject flashes
-- white, grains gather from it and settle), sketch (the subject outlined,
-- inked, painted; then the old one folds away), pencil (a sheet sweeps
-- across: pencil on paper, flat paint, the picture), cutout (the subject
-- traced, filled flat, then pictured; a dark slab brings the background),
-- or random (the default: another each time). Between modes that don't
-- both fill the screen it fades.

local conf = require "conf"

local wallshow = {}

wallshow.kinds = { "ink", "dust", "sketch", "pencil", "cutout" }
local seconds = { ink = 2.6, dust = 2.8, sketch = 3.2, pencil = 2.8, cutout = 2.6 }
local fade = 0.45

local function chosen(last)
  local want = conf.get("wallpaper", "transition", "random")
  if seconds[want] then return want end
  local pick
  repeat pick = wallshow.kinds[math.random(#wallshow.kinds)] until pick ~= last or #wallshow.kinds < 2
  return pick
end

-- What was there before a change, kept until the new one has taken over.
-- The image is decoded off the main thread: until it's ready the old one
-- stays.
-- Kept as "image|mode|kind" when the component runs again, as the new
-- wallpaper's colours make it do in the middle of the change: the change
-- goes on where it was.
local kept = callia.keep("wallshow.under", "")
local under = {}
setmetatable(under, { __index = function(_, key)
  if key ~= "value" then return nil end
  local image, mode, kind = kept.value:match("^(.*)|([^|]*)|([^|]*)$")
  return image and { image = image, mode = mode, kind = kind } or nil
end })
local done
local function finish(kind)
  if done then done:stop() end
  done = callia.after(seconds[kind] + 0.1, function() kept.value = "" end)
end
if kept.value ~= "" then finish(kept.value:match("|([^|]*)$") or "ink") end
callia.on_change(function() return (wallpaper.image or "") .. "|" .. wallpaper.mode end, function(_, before)
  local image, mode = before:match("^(.*)|([^|]*)$")
  local last = under.value
  local kind = chosen(last and last.kind)
  kept.value = image ~= "" and (image .. "|" .. mode .. "|" .. kind) or ""
  finish(kind)
end)

local fits = { fill = "cover", fit = "contain", stretch = "fill", center = "center" }
local function fills(mode) return mode == "fill" or mode == "stretch" end

local function picture(shown, old, fit)
  -- The transition when both fill the screen (and, for ink, the map is
  -- ready); a fade otherwise.
  local kind = old and old.kind or "ink"
  local plays = old and old.image ~= shown.image and fills(old.mode) and fills(shown.mode)
                and (kind ~= "ink" or wallpaper.map)
  return Image {
    shown.image, id = shown.mode .. ":" .. shown.image,
    fit = fit or fits[shown.mode] or "cover",
    self = "stretch",
    previous = plays and old.image or nil,
    map = plays and wallpaper.map or nil,
    transition = plays and kind or nil,
    enter = old and (plays and { progress = 0 } or { opacity = 0 }) or nil,
    animate = plays and { progress = ease { duration = seconds[kind], curve = "linear" } } -- Each paces its own phases.
      or { opacity = ease { duration = fade, curve = "out" } },
  }
end

function wallshow.layers(t)
  t = t or {}
  local list = {}
  local old = under.value
  local plays = old and fills(old.mode) and fills(wallpaper.mode) and (old.kind ~= "ink" or wallpaper.map)
  -- The fade needs the old one drawn under; the transition draws it itself.
  if old and old.mode ~= "solid" and not plays then
    list[#list + 1] = picture({ image = old.image, mode = old.mode }, nil, t.fit)
  end
  if wallpaper.image then
    list[#list + 1] = picture({ image = wallpaper.image, mode = wallpaper.mode }, old, t.fit)
  end
  return list
end

return wallshow
