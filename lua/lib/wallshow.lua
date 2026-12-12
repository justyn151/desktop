-- The wallpaper as drawn, with the change from the last one animated:
-- local wallshow = require "wallshow". shell/wallpaper.lua draws it on the
-- desktop, the editor's card draws it again in small, both the same way.
--
--   wallshow.layers { fit = "screen" }   the Images, old under new while
--                                        a change plays (fit: the mode's
--                                        own unless given; still: a video
--                                        as its poster frame)
--
-- Each display's own, when they have one each (wallpaper.on(screen.name)).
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

-- What was there before a change, kept until the new one has taken over, for
-- each display: they can have a wallpaper each (wallpaper.on). The image is
-- decoded off the main thread: until it's ready the old one stays.
-- Kept as lines of "display<tab>image|mode|kind" when the component runs
-- again, as the new wallpaper's colours make it do in the middle of the
-- change: the change goes on where it was. What each showed last is kept too,
-- for a change that came with the run (picker.conf's [wallpaper] displays).
local kept = callia.keep("wallshow.under", "")
local seen = callia.keep("wallshow.seen", "")

local function parse(text)
  local map = {}
  for name, value in text:gmatch("([^\t\n]*)\t([^\n]*)\n") do map[name] = value end
  return map
end
local function write(map)
  local names, lines = {}, {}
  for name in pairs(map) do names[#names + 1] = name end
  table.sort(names)
  for _, name in ipairs(names) do lines[#lines + 1] = name .. "\t" .. map[name] .. "\n" end
  return table.concat(lines)
end

local function under(name)
  local image, mode, kind = (parse(kept.value)[name] or ""):match("^(.*)|([^|]*)|([^|]*)$")
  return image and { image = image, mode = mode, kind = kind } or nil
end

local done = {}
local function finish(name, kind)
  if done[name] then done[name]:stop() end
  done[name] = callia.after(seconds(kind) + 0.1, function()
    done[name] = nil
    local map = parse(kept.value)
    map[name] = nil
    kept.value = write(map)
  end)
end
for name, value in pairs(parse(kept.value)) do finish(name, value:match("|([^|]*)$") or "ink") end

-- What each display shows now; "" is the shared one.
local function showing()
  local map = { [""] = (wallpaper.image or "") .. "|" .. wallpaper.mode }
  for _, display in ipairs(callia.displays()) do
    local on = wallpaper.on(display.name)
    map[display.name] = (on.image or "") .. "|" .. on.mode
  end
  return write(map)
end

local function follow(now)
  local before, after, changes = parse(seen.value), parse(now), parse(kept.value)
  seen.value = now
  local kinds = {} -- The same change on several displays plays the same there.
  for name, value in pairs(after) do
    local old = before[name]
    if old and old ~= value then
      local image, mode = old:match("^(.*)|([^|]*)$")
      if not kinds[value] then
        local last = under(name)
        kinds[value] = chosen(last and last.kind)
      end
      changes[name] = image ~= "" and (image .. "|" .. mode .. "|" .. kinds[value]) or nil
      finish(name, kinds[value])
    end
  end
  kept.value = write(changes)
end
follow(showing())
callia.on_change(showing, follow)

local fits = { fill = "cover", fit = "contain", stretch = "fill", center = "center" }
local function fills(mode) return mode == "fill" or mode == "stretch" end

local function picture(shown, old, fit)
  -- The transition when both fill the screen (and, for ink, the map is
  -- ready); a fade otherwise.
  local kind = old and old.kind or "ink"
  local plays = old and old.image ~= shown.image and fills(old.mode) and fills(shown.mode)
                and (kind ~= "ink" or shown.map)
  return Image {
    shown.image, id = shown.mode .. ":" .. shown.image,
    fit = fit or fits[shown.mode] or "cover",
    self = "stretch",
    previous = plays and old.image or nil,
    map = plays and shown.map or nil,
    transition = plays and kind or nil,
    enter = old and (plays and { progress = 0 } or { opacity = 0 }) or nil,
    animate = plays and { progress = ease { duration = seconds(kind), curve = "linear" } } -- Each paces its own phases.
      or { opacity = ease { duration = fade, curve = "out" } },
  }
end

function wallshow.layers(t)
  t = t or {}
  local list = {}
  local name = screen.name or ""
  local now = wallpaper.on(name)
  local old = under(name)
  local plays = old and fills(old.mode) and fills(now.mode) and (old.kind ~= "ink" or now.map)
  -- The fade needs the old one drawn under; the transition draws it itself.
  if old and old.mode ~= "solid" and not plays then
    list[#list + 1] = picture({ image = old.image, mode = old.mode }, nil, t.fit)
  end
  if now.image then
    list[#list + 1] = picture({ image = now.image, mode = now.mode, map = now.map }, old, t.fit)
  end
  -- A video: its poster frame is the still above (the palette, the change,
  -- the frost); once the change is over, the video plays over it.
  if now.video and not old and not t.still then
    list[#list + 1] = Image {
      now.video, id = "video:" .. now.video, self = "stretch",
      fit = t.fit or fits[now.mode] or "cover",
      enter = { opacity = 0 }, exit = { opacity = 0 },
      animate = { opacity = ease { duration = fade, curve = "out" } },
    }
  end
  return list
end

return wallshow
