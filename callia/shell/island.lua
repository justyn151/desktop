-- The island: what's playing, as a pill at the top of the screen, in its
-- cover's colours (under the bar when the bar is at the top). Rest the
-- pointer on it and it grows into the player: the cover, the track, the
-- timeline dancing to the sound, previous, play or pause, next. Click it to
-- keep it open, and again to let it go. Scroll on it for the next or
-- previous track. `callia msg island toggle` does what a click does.
--
-- callia.conf's [bar] media chooses where what's playing shows: "island"
-- (here, the default), "bar" (a chip in the bar) or "off". Settings sets it.
--
-- It shows more than music, the most pressing first:
--   a flash for a moment: something copied, a Bluetooth device coming or
--     going, the keyboard layout (`callia msg island layout NAME`), a
--     progress finished;
--   a progress: `callia msg island progress ID PERCENT [LABEL]`, then
--     `progress ID done` (or `progress ID cancel`);
--   recording: `callia msg island recording start` (or stop), with how long;
--   a timer: `callia msg island timer 5m [LABEL]` (90s, 1h, or seconds),
--     counting down; a right-click or `timer stop` ends it; done, it says
--     so until clicked;
--   what's playing;
-- and, at the end of whichever shows (or alone), the camera and the
-- microphone while an app uses them.

local conf = require "conf"
local player = require "player"
local ui = require "ui"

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

-- The music stopping closes it.
callia.on_change(function() return media.present end, function(present)
  if not present then stop() pinned.value = false set_open(false) end
end)

-- The other states. Kept (callia.keep) where they last: a timer and a
-- recording outlive the file running again.
local timer_end = callia.keep("timer_end", 0)       -- When it's up, in seconds since the epoch; 0: none.
local timer_label = callia.keep("timer_label", "")
local timer_done = callia.keep("timer_done", false)  -- Up, and not seen yet.
local recording_since = callia.keep("recording_since", 0)
local progress = state({})  -- { { id, percent, label } }, in the order they came.
local flash = state(nil)    -- { icon, text } for a moment.
local now = state(os.time())
local flash_timer

local function flash_show(icon, text, seconds)
  flash.value = { icon = icon, text = text }
  if flash_timer then flash_timer:stop() end
  flash_timer = callia.after(seconds or 2.2, function() flash_timer = nil flash.value = nil end)
end

-- The clock, only while something counts.
callia.every(1, function()
  if timer_end.value > 0 or recording_since.value > 0 then
    now.value = os.time()
    if timer_end.value > 0 and now.value >= timer_end.value then
      timer_end.value = 0
      timer_done.value = true
    end
  end
end)

local function seconds_of(text)
  local n, unit = tostring(text or ""):match("^(%d+)([smh]?)$")
  if not n then return nil end
  return tonumber(n) * (unit == "m" and 60 or unit == "h" and 3600 or 1)
end

local function clock_text(seconds)
  seconds = math.max(0, seconds)
  local h, m, sec = seconds // 3600, seconds % 3600 // 60, seconds % 60
  if h > 0 then return string.format("%d:%02d:%02d", h, m, sec) end
  return string.format("%d:%02d", m, sec)
end

local function set_progress(id, percent, label)
  local list, found = {}, false
  for _, p in ipairs(progress.value) do
    if p.id == id then
      found = true
      if percent then list[#list + 1] = { id = id, percent = percent, label = label or p.label } end
    else
      list[#list + 1] = p
    end
  end
  if percent and not found then list[#list + 1] = { id = id, percent = percent, label = label or id } end
  progress.value = list
end

-- A Bluetooth device coming or going.
callia.on_change(function() return bluetooth.present and bluetooth.device or false end, function(device, before)
  if device and device ~= before then flash_show("bluetooth_connected", device, 2.6)
  elseif before and not device then flash_show("bluetooth_disabled", before .. " left", 2.2) end
end)

-- `callia msg island toggle` opens it and keeps it open, or lets it go.
callia.on_message(function(what, a, b, c)
  if what == "toggle" then click("left")
  elseif what == "hide" then stop() pinned.value = false set_open(false)
  elseif what == "timer" then
    if a == "stop" then timer_end.value, timer_done.value = 0, false return end
    local seconds = seconds_of(a)
    if not seconds or seconds <= 0 then error("island: timer 5m, 90s, 1h or seconds, or timer stop") end
    timer_end.value, timer_label.value, timer_done.value = os.time() + seconds, b or "", false
    now.value = os.time()
  elseif what == "recording" then
    if a == "stop" then recording_since.value = 0
    else recording_since.value = os.time() now.value = os.time() end
  elseif what == "progress" then
    if not a then error("island: progress ID PERCENT [LABEL], or progress ID done") end
    if b == "done" then
      local label = a
      for _, p in ipairs(progress.value) do if p.id == a then label = p.label end end
      set_progress(a, nil)
      flash_show("check_circle", label .. " done")
    elseif b == "cancel" then set_progress(a, nil)
    else
      local percent = tonumber(b)
      if not percent then error("island: progress ID PERCENT [LABEL]") end
      set_progress(a, math.max(0, math.min(100, percent)), c)
    end
  elseif what == "layout" then flash_show("keyboard", a or "Layout", 1.6)
  elseif what == "copied" then
    flash_show(a == "image" and "image" or a == "files" and "folder" or "content_paste",
               "Copied" .. (b and b ~= "" and (" · " .. b) or ""), 2)
  end
end)

-- The camera in use: who holds a video device (only this user's apps can be seen).
local camera = exec.poll("fuser /dev/video* 2>/dev/null", 3)
local function camera_on() return (camera.value or ""):match("%d") ~= nil end
local function mic_on()
  for _, r in ipairs(audio.recorders and audio.recorders() or {}) do if r.active then return r.app end end
end

local function island()
  local open = expanded.value
  local c = player.colors()
  return Box {
    id = "island",
    radius = style.round(open and 28 or compact_height / 2),
    background = c.background, clip = true,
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

-- A state other than the music: a pill of its icon, its text and what
-- else it has (a number, a bar), the camera and microphone at its end.
local function privacy()
  local items = {}
  if camera_on() then items[#items + 1] = Icon { "videocam", id = "privacy:camera", size = 16, fill = 1, color = style.tertiary } end
  if mic_on() then items[#items + 1] = Icon { "mic", id = "privacy:mic", size = 16, fill = 1, color = style.tertiary } end
  if #items == 0 then return nil end
  return Row { id = "privacy", gap = 2, align = "center", enter = { opacity = 0, scale = 0.6 }, exit = { opacity = 0 },
               animate = { opacity = style.fade, scale = style.quick }, items }
end

local function state_pill(t)
  return Box {
    id = "island", height = compact_height, radius = style.round(compact_height / 2),
    background = t.background or style.inverse, clip = true, shadow = style.shadow, origin_y = 0,
    cursor = t.on_click and "pointer" or "default",
    enter = { opacity = 0, scale = 0.6, translate_y = -12 }, exit = { opacity = 0, scale = 0.6, translate_y = -12 },
    animate = { width = style.slide, radius = style.slide, background = style.soft, opacity = style.soft,
                scale = style.slide, translate_y = style.slide },
    on_click = t.on_click or function() end,
    -- A progress: its bar along the foot, the done part's share of the width.
    t.fraction and Row {
      id = "island:bar", self = "stretch", height = compact_height, align = "end",
      Box { grow = math.max(0.001, t.fraction), height = 3, background = style.inverse_primary,
            animate = { width = style.slide } },
      Box { grow = math.max(0.001, 1 - t.fraction), height = 3 },
    } or nil,
    Row {
      id = "island:" .. t.key, height = compact_height, gap = 8, align = "center", padding = { 0, 14, 0, 10 },
      enter = { opacity = 0 }, exit = { opacity = 0 }, animate = { opacity = style.fade },
      t.icon and Box { width = 24, height = 24, shape = t.shape or "circle", justify = "center", align = "center",
                       background = t.icon_background or callia.alpha(style.on_inverse, 0.14),
                       Icon { t.icon, size = 15, fill = 1, color = t.icon_color or style.on_inverse } } or nil,
      t.text and ui.text(t.text, { size = 13, weight = "semibold", color = style.on_inverse, marquee = true,
                                   max_width = 260 }) or nil,
      t.number and ui.roll { t.number, id = "island:number", font = style.font, size = 15, weight = 650, stretch = 75,
                             round = 100, color = t.number_color or style.on_inverse } or nil,
      privacy(),
    },
  }
end

-- Which state shows: the most pressing.
local function other_state()
  local f = flash.value
  if f then return state_pill { key = "flash", icon = f.icon, text = f.text } end
  local p = progress.value[1]
  if p then
    return state_pill { key = "progress:" .. p.id, icon = "downloading", text = p.label,
                        number = string.format("%d%%", math.floor(p.percent + 0.5)), fraction = p.percent / 100 }
  end
  if recording_since.value > 0 then
    return state_pill { key = "recording", icon = "fiber_manual_record", icon_color = style.on_danger,
                        icon_background = style.danger, text = "Recording",
                        number = clock_text(now.value - recording_since.value) }
  end
  if timer_done.value then
    return state_pill { key = "timer-done", icon = "alarm", shape = "cookie9", icon_background = style.primary,
                        icon_color = style.on_primary,
                        text = timer_label.value ~= "" and (timer_label.value .. " · time's up") or "Time's up",
                        on_click = function() timer_done.value = false end }
  end
  if timer_end.value > 0 then
    return state_pill { key = "timer", icon = "timer", text = timer_label.value ~= "" and timer_label.value or nil,
                        number = clock_text(timer_end.value - now.value),
                        on_click = function(button) if button == "right" then timer_end.value = 0 end end }
  end
  return nil
end

local function music_showing() return mode == "island" and media.present and media.title ~= nil end

local function shown()
  local other = other_state()
  if other then return other end
  if music_showing() then return island() end
  -- Nothing else: the camera or microphone alone.
  local p = privacy()
  if p then
    return Box { id = "island", height = compact_height - 8, padding = { 0, 10 }, radius = style.round(14),
                 background = style.inverse, justify = "center", align = "center", shadow = style.shadow,
                 enter = { opacity = 0, scale = 0.6 }, exit = { opacity = 0, scale = 0.6 },
                 animate = { width = style.slide, opacity = style.soft, scale = style.slide }, p }
  end
  return nil
end

return Layer {
  layer = "top",
  anchor = "top",
  height = 270,
  exclusive = 0,   -- Under the bar's zone when the bar is at the top.
  input = "shape", -- Only the island takes the pointer; around it, the windows below do.
  namespace = "callia-island",
  visible = function()
    return music_showing() or flash.value ~= nil or #progress.value > 0 or recording_since.value > 0
      or timer_end.value > 0 or timer_done.value or camera_on() or mic_on() ~= nil
  end,
  Column {
    self = "stretch", align = "center", justify = "start", padding = { 6, 0, 0, 0 },
    shown,
  },
}
