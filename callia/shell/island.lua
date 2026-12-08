-- The island: what's playing, as a pill at the top of the screen, in its
-- cover's colours (under the bar when the bar is at the top). Rest the
-- pointer on it and it grows into the player: the cover, the track, the
-- timeline dancing to the sound, previous, play or pause, next. Click it to
-- keep it open, and again to let it go. Scroll on it for the next or
-- previous track. `callia msg island toggle` does what a click does.
--
-- callia.conf's [bar] media chooses where what's playing shows: "island"
-- (here, the default), "bar" (a chip in the bar) or "off". Settings sets it.

local conf = require "conf"
local player = require "player"

local mode = conf.get("bar", "media", "island")
local open_width = 380
local compact_height = 36

local expanded = state(false)
local pinned = state(false)

local timer
local function stop() if timer then timer:stop() timer = nil end end

-- Open or closed; the player follows the sound only while it's open.
local function set_open(on)
  expanded.value = on
end

-- The bars in the compact form dance too, so it samples the sound all along
-- (nothing builds while it's quiet).
if mode == "island" then player.showing("island", true) end

-- Opens after the pointer rests a moment, closes a little after it leaves:
-- passing over it on the way somewhere does nothing.
local function hover(inside)
  stop()
  if inside then
    timer = callia.after(0.18, function() timer = nil set_open(true) end)
  elseif not pinned.value then
    timer = callia.after(0.4, function() timer = nil set_open(false) end)
  end
end

local function click(button)
  if button ~= "left" then return end
  stop()
  pinned.value = not pinned.value
  set_open(pinned.value)
end

-- `callia msg island toggle` opens it and keeps it open, or lets it go.
callia.on_message(function(what)
  if what == "toggle" then click("left")
  elseif what == "hide" then stop() pinned.value = false set_open(false) end
end)

-- The music stopping closes it.
callia.on_change(function() return media.present end, function(present)
  if not present then stop() pinned.value = false set_open(false) end
end)

local function island()
  local open = expanded.value
  local c = player.colors()
  return Box {
    id = "island",
    radius = style.round(open and 28 or compact_height / 2),
    background = c.background, clip = true,
    border = 1, border_color = callia.alpha(c.ink, 0.08),
    shadow = open and style.shadow_high or style.shadow,
    origin_y = 0,
    enter = { opacity = 0, scale = 0.6, translate_y = -12 }, exit = { opacity = 0, scale = 0.6, translate_y = -12 },
    animate = { width = style.slide, height = style.slide, radius = style.slide, background = style.soft,
                opacity = style.soft, scale = style.slide, translate_y = style.slide },
    on_hover = hover,
    on_click = click,
    on_scroll = function(steps) if steps > 0 then media.next() else media.previous() end end,
    open and player.card { id = "island-card", width = open_width, padding = 16, radius = 28,
                           enter = { opacity = 0 }, exit = { opacity = 0 } }
      or Box { id = "island-compact", enter = { opacity = 0 }, exit = { opacity = 0 },
               animate = { opacity = style.soft }, player.compact { height = compact_height, fill = true } },
  }
end

return Layer {
  layer = "top",
  anchor = "top",
  height = 270,
  exclusive = 0,   -- Under the bar's zone when the bar is at the top.
  input = "shape", -- Only the island takes the pointer; around it, the windows below do.
  namespace = "callia-island",
  visible = function() return mode == "island" and media.present and media.title ~= nil end,
  Column {
    self = "stretch", align = "center", justify = "start", padding = { 6, 0, 0, 0 },
    island,
  },
}
