-- curtain: a phone's lock screen. The clock fills the screen over the
-- wallpaper; a key or a click lifts it like a curtain, and under it is
-- the chosen user, their password, and the others to switch to. Left
-- alone, the curtain falls again. A second theme shipped with login, laid
-- out unlike the first, to show that `greeter` is enough to build any
-- screen on.

local config = greeter.config
local function option(name, default)
  local value = config[name]
  if value == nil or value == "" then return default end
  return value
end

local fg, font = theme.foreground, style.font
local soft, slide = style.soft, style.slide
local users = greeter.users
local listed = greeter.list_users and #users > 0

local function find_user(name)
  for _, person in ipairs(users) do
    if person.name == name then return person end
  end
end

local user = state(find_user(greeter.user) and greeter.user or (users[1] and users[1].name) or (greeter.user or ""))
local password = state("")
local answer = state("")
local open = state(false) -- The curtain lifted.
local shake = state(0)

-- The curtain falls again after `idle` seconds without a key or a click.
local idle = math.max(5, tonumber(option("idle", 30)) or 30)
local fall
local function touched()
  if fall then fall:stop() end
  fall = callia.after(idle, function()
    if not greeter.busy then open.value, password.value = false, "" end
  end)
end

local function lift()
  open.value = true
  touched()
  callia.focus(user.value == "" and "user" or "password")
end

callia.on_change(function() return greeter.failures end, function(now, before)
  if before and now > before then
    shake.value = 30
    callia.after(0.05, function() shake.value = 0 end)
  end
end)

greeter.leave_after(0.5)

local function login()
  if greeter.busy or user.value == "" then return end
  local person = find_user(user.value)
  greeter.login(user.value, password.value, person and person.session or nil)
  password.value = ""
end

local function initials(person)
  local letters = {}
  for word in (person.real_name or person.name):gmatch("%S+") do
    letters[#letters + 1] = utf8.char(utf8.codepoint(word, 1))
    if #letters == 2 then break end
  end
  return table.concat(letters):upper()
end

local function face(person, size)
  if person.avatar then
    return Image { person.avatar, width = size, height = size, fit = "cover", radius = size / 2 }
  end
  return Box {
    width = size, height = size, radius = size / 2, background = callia.alpha(fg, 0.18),
    Text { initials(person), size = size * 0.36, font = font, bold = true, color = fg },
  }
end

-- The picture behind: the chosen user's shared wallpaper, else the
-- option's, else a gradient.
local function backdrop()
  local person = find_user(user.value)
  local path = person and person.wallpaper or option("image", nil)
  local image = path and greeter.image(path)
  if not image then
    return Box { self = "stretch", gradient = { style.tone(0.1), callia.mix(theme.background, theme.accent, 0.4), angle = 70 } }
  end
  -- Blurred while the curtain is up and the fields are in front of it.
  local source = open.value and image.soft or image.image
  return Image {
    source, id = "picture:" .. source, fit = "cover", self = "stretch",
    enter = { opacity = 0 }, exit = { opacity = 0 }, animate = { opacity = ease { duration = 0.5 } },
  }
end

local function field(id, value, placeholder, secret, submit)
  return Row {
    id = id .. "-box", width = 280, height = 46, radius = style.round(23), padding = { 0, 18 }, align = "center",
    background = callia.alpha("#000000", 0.35),
    border = 1, border_color = function() return greeter.error and style.danger or callia.alpha(fg, 0.25) end,
    animate = { border_color = soft },
    Input {
      id = id, grow = 1, size = 16, font = font, color = fg,
      placeholder = placeholder, placeholder_color = callia.alpha(fg, 0.6),
      value = function() return value.value end, secret = secret,
      on_change = function(text) value.value = text touched() end,
      on_submit = submit,
    },
  }
end

-- What the curtain hides: the user, the password, the other users. It's
-- there only while the curtain is up.
local function door()
  if not open.value then return nil end
  local person = find_user(user.value)
  local others = { gap = 18 }
  for _, u in ipairs(users) do
    if u.name ~= user.value then
      others[#others + 1] = Column {
        id = "other-" .. u.name, align = "center", gap = 6, opacity = 0.75,
        hovered = { opacity = 1 }, animate = { opacity = soft },
        on_click = function()
          if greeter.busy then return end
          user.value, password.value = u.name, ""
          touched()
        end,
        face(u, 44),
        Text { u.real_name, size = 12, font = font, color = fg, max_width = 90, max_lines = 1 },
      }
    end
  end
  return Column {
    id = "door", align = "center", gap = 14,
    enter = { opacity = 0, translate_y = 60 }, exit = { opacity = 0, translate_y = 60 },
    animate = { opacity = soft, translate_y = slide },

    function() -- Who's logging in, when someone's chosen.
      if not person then return nil end
      return Column { align = "center", gap = 14,
        face(person, 112),
        Text { person.real_name, size = 24, font = font, color = fg, bold = true },
      }
    end,
    Column {
      align = "center", gap = 12,
      translate_x = function() return shake.value end,
      animate = { translate_x = spring { stiffness = 1400, damping = 9 } },
      function()
        if listed then return nil end
        return field("user", user, "User", false, function() callia.focus("password") end)
      end,
      function()
        local prompt = greeter.prompt
        if prompt then
          return Column { align = "center", gap = 10,
            Text { prompt.text, size = 15, font = font, color = fg },
            field("answer", answer, "", prompt.kind == "secret",
              function(text) answer.value = "" greeter.answer(text) end),
          }
        end
        return field("password", password, "Password", true, login)
      end,
      Text {
        function()
          if greeter.busy and not greeter.prompt then return "Logging in…" end
          return greeter.error or greeter.message or (greeter.capslock and "Caps Lock is on") or ""
        end,
        size = 14, font = font, color = function() return greeter.error and style.danger or callia.alpha(fg, 0.75) end,
      },
    },
    Box { height = 24 },
    listed and #others > 0 and Row(others) or nil,
  }
end

-- The curtain: the clock, lifted away when open.
local curtain = Column {
  id = "curtain", align = "center", gap = 4,
  opacity = function() return open.value and 0 or 1 end,
  translate_y = function() return open.value and -420 or 0 end,
  animate = { opacity = ease { duration = 0.3 }, translate_y = slide },
  Text { function() return clock.format(option("clock_format", "%H:%M")) end,
    size = 168, font = font, color = fg, bold = true },
  Text { function() return clock.format(option("date_format", "%A, %d %B")) end,
    size = 24, font = font, color = callia.alpha(fg, 0.85) },
}

return Layer {
  layer = "overlay", anchor = "fill", output = "focused", keyboard = "exclusive", namespace = "login",
  on_key = function(key)
    if not open.value then lift() return true end
    touched()
    if key == "Escape" then
      if greeter.busy then greeter.cancel() else open.value, password.value = false, "" end
      return true
    end
  end,
  backdrop,
  Box { self = "stretch", background = callia.alpha("#000000", tonumber(option("dim", 0.3)) or 0.3) },
  Box {
    self = "stretch",
    opacity = function() return greeter.leaving and 0 or 1 end,
    animate = { opacity = ease { duration = 0.5 } },
    on_click = function() if not open.value then lift() end end,
    curtain,
    door,
    Text {
      "Press a key to log in", size = 14, font = font, color = callia.alpha(fg, 0.7), self = "end",
      padding = 40,
      opacity = function() return open.value and 0 or 1 end, animate = { opacity = soft },
    },
  },
}
