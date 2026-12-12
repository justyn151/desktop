-- The wallpaper as drawn, with the change from the last one animated:
-- local wallshow = require "wallshow". shell/wallpaper.lua draws it on the
-- desktop, the editor's card draws it again in small, both the same way.
--
--   wallshow.layers { fit = "screen" }   the Images, old under new while
--                                        a change plays (fit: the mode's
--                                        own unless given; still: a video
--                                        as its poster frame)
--
-- How a change plays is picker.conf's [wallpaper] transition: one of
-- lib/transitions.lua's (the subject's: ink, pencil, cutout, focus;
-- by depth: recede, fog, dolly, sonar; the simple ones: fade, wipe, iris, blinds, shatter, swirl,
-- zoom, glitch, tiles, ripple; sand: vortex, globe, galaxy, tornado, bloom,
-- drift), a family (subject, depth, simple or sand: another of it
-- each time) or random (the default: another of any each time); [wallpaper]
-- length how long it plays (own, or seconds). Between modes that don't both
-- fill the screen it fades.

local conf = require "conf"
local transitions = require "transitions"

local wallshow = {}

local fade = 0.45
local function seconds(kind) return transitions.seconds(kind, conf.get("wallpaper", "length", "own")) end

local function chosen(last)
  return transitions.pick(conf.get("wallpaper", "transition", "random"), last)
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
  done = callia.after(seconds(kind) + 0.1, function() kept.value = "" end)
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
    animate = plays and { progress = ease { duration = seconds(kind), curve = "linear" } } -- Each paces its own phases.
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
  -- A video: its poster frame is the still above (the palette, the change,
  -- the frost); once the change is over, the video plays over it.
  if wallpaper.video and not old and not t.still then
    list[#list + 1] = Image {
      wallpaper.video, id = "video:" .. wallpaper.video, self = "stretch",
      fit = t.fit or fits[wallpaper.mode] or "cover",
      enter = { opacity = 0 }, exit = { opacity = 0 },
      animate = { opacity = ease { duration = fade, curve = "out" } },
    }
  end
  return list
end

return wallshow
