-- login's default theme: the desktop's look, from the same `style` as
-- callia's shell, laid out as SDDM's usual screen. A clock, the users as a
-- row of avatars (the last one to log in chosen), the chosen user's
-- password, a Caps Lock warning, and an error that shakes. Along the top
-- the machine's name, the battery, the keyboard layout and the session;
-- along the bottom, suspend, reboot and power off. It runs as the greeter
-- user, in a sandbox: `greeter` is how it logs anyone in, and it can't run
-- programs or read files.

local config = greeter.config
local fg = theme.foreground
local font = style.font
local quick, soft = style.quick, style.soft
local hover = callia.alpha(fg, 0.08)

local icons = {
  session = "\u{f0379}", keyboard = "\u{f030c}", chevron = "\u{f0140}", check = "\u{f012c}",
  suspend = "\u{f0904}", reboot = "\u{f0709}", poweroff = "\u{f0425}", caps = "\u{f0632}",
  battery = "\u{f0079}", charging = "\u{f0084}", back = "\u{f004d}",
}

-- The users, once: who's there doesn't change while the screen is up.
local users = greeter.users
local listed = greeter.list_users and #users > 0

local function find_user(name)
  for _, person in ipairs(users) do
    if person.name == name then return person end
  end
end

local function first_user()
  if find_user(greeter.user) then return greeter.user end
  return users[1] and users[1].name or (greeter.user or "")
end

local user = state(listed and first_user() or (greeter.user or ""))
local password = state("")
local answer = state("")
local shake = state(0) -- The fields' offset, sprung back to 0: a shake.
local menu = state(nil) -- "session" or "layout" while its menu is open.

-- The session: the chosen user's last one, until another is picked.
local function session_of(name)
  local known = find_user(name)
  return known and known.session or greeter.session
end
local session = state(session_of(user.value))

local function session_name(id)
  for _, s in ipairs(greeter.sessions) do
    if s.id == id then return s.name end
  end
  return id or "No sessions"
end

local function choose(name)
  if greeter.busy or user.value == name then return end
  user.value, password.value = name, ""
  session.value = session_of(name)
  callia.focus("password")
end

-- Each failure shakes the fields.
callia.on_change(function() return greeter.failures end, function(now, before)
  if before and now > before then
    shake.value = 28
    callia.after(0.05, function() shake.value = 0 end)
  end
end)

local function login()
  if greeter.busy then return end
  if user.value == "" then return callia.focus("user") end
  greeter.login(user.value, password.value, session.value)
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

-- A user's picture, or their initials on the accent.
local function avatar(person, size)
  local round = style.round(size / 2)
  if person.avatar then
    return Image { person.avatar, width = size, height = size, fit = "cover", radius = round }
  end
  return Box {
    width = size, height = size, radius = round, background = callia.mix(style.primary, theme.background, 0.35),
    Text { initials(person), size = size * 0.36, font = font, bold = true, color = fg },
  }
end

local function user_card(person)
  local chosen = function() return user.value == person.name end
  return Column {
    id = "user-" .. person.name, align = "center", gap = 10, padding = 10, radius = style.round(20),
    opacity = function() return chosen() and 1 or 0.55 end,
    scale = function() return chosen() and 1 or 0.86 end,
    hovered = { background = hover },
    animate = { opacity = soft, scale = quick, background = soft },
    on_click = function() choose(person.name) end,
    Box {
      padding = 3, radius = style.round(60),
      border = 2, border_color = function() return chosen() and style.primary or style.clear end,
      animate = { border_color = soft },
      avatar(person, 96),
    },
    Text { person.real_name, size = 15, font = font, color = fg, max_width = 150, max_lines = 1 },
  }
end

local function field(id, value, placeholder, options)
  return Row {
    id = id .. "-box",
    width = 300, height = 48, radius = style.round(24), padding = { 0, 20 }, align = "center",
    background = style.container,
    border = 1,
    border_color = function()
      return greeter.error and id ~= "user" and style.danger or style.outline
    end,
    animate = { border_color = soft },
    Input {
      id = id, grow = 1, size = 16, font = font, color = fg,
      placeholder = placeholder, placeholder_color = style.on_variant,
      value = function() return value.value end,
      secret = options.secret, focus = options.focus,
      on_change = function(text) value.value = text end,
      on_submit = options.submit,
    },
  }
end

local function status()
  if greeter.busy and not greeter.prompt then return "Logging in…" end
  return greeter.error or greeter.message or ""
end

-- A chip along the top, with its menu below it while open.
local function chip(name, icon, label, items)
  return Box {
    Row {
      id = name .. "-chip", height = 36, padding = { 0, 14 }, gap = 8, align = "center",
      radius = style.round(18), background = style.container,
      hovered = { background = style.container_high },
      animate = { background = soft },
      on_click = function() menu.value = menu.value ~= name and name or nil end,
      Icon { icon, size = 16, color = style.on_variant },
      Text { label, size = 14, font = font, color = fg },
      Icon { icons.chevron, size = 16, color = style.on_variant },
    },
    function()
      if menu.value ~= name then return nil end
      local rows = {}
      for i, item in ipairs(items()) do
        rows[i] = Row {
          id = name .. "-item-" .. i, height = 36, padding = { 0, 12 }, gap = 10, align = "center",
          radius = style.round(10), hovered = { background = hover },
          on_click = function() menu.value = nil item.pick() end,
          Box { width = 16, item.chosen and Icon { icons.check, size = 16, color = style.primary } or nil },
          Text { item.label, size = 14, font = font, color = fg },
        }
      end
      rows.id, rows.place = name .. "-menu", "below"
      rows.on_close = function() menu.value = nil end
      rows.min_width = 200
      rows.padding, rows.gap, rows.radius = 6, 2, style.round(16)
      rows.background, rows.border, rows.border_color = style.surface, 1, style.outline
      rows.shadow = style.shadow_high
      rows.enter = { opacity = 0, translate_y = -4 }
      rows.animate = { opacity = soft, translate_y = quick }
      return Popup(rows)
    end,
  }
end

local function session_items()
  local items = {}
  for _, s in ipairs(greeter.sessions) do
    items[#items + 1] = { label = s.name, chosen = s.id == session.value, pick = function() session.value = s.id end }
  end
  return items
end

local function layout_items()
  local items = {}
  for i, name in ipairs(greeter.layouts) do
    items[#items + 1] = { label = name, chosen = i == greeter.layout, pick = function() greeter.set_layout(i) end }
  end
  return items
end

local function top_bar()
  return Row {
    self = "stretch", padding = 20, gap = 10, align = "center",
    Text { greeter.hostname or "", size = 15, font = font, color = style.on_variant },
    Spacer {},
    function()
      if not battery.present then return nil end
      return Row { gap = 6, align = "center", padding = { 0, 8 },
        Icon { battery.charging and icons.charging or icons.battery, size = 16, color = style.on_variant },
        Text { battery.percent .. "%", size = 14, font = font, color = style.on_variant },
      }
    end,
    function()
      local layouts = greeter.layouts
      if #layouts < 2 then return nil end
      return chip("layout", icons.keyboard, layouts[greeter.layout] or "", layout_items)
    end,
    function()
      if #greeter.sessions < 2 then return nil end
      return chip("session", icons.session, session_name(session.value), session_items)
    end,
  }
end

local function power_button(name, label)
  local power = greeter.power
  if not power["can_" .. name] then return nil end
  return Column {
    id = "power-" .. name, align = "center", gap = 6, padding = { 8, 10 }, radius = style.round(14),
    hovered = { background = hover }, animate = { background = soft },
    on_click = function() power[name]() end,
    Box {
      width = 44, height = 44, radius = style.round(22), background = style.container,
      Icon { icons[name], size = 20, color = fg },
    },
    Text { label, size = 12, font = font, color = style.on_variant },
  }
end

local function password_area()
  local prompt = greeter.prompt
  if prompt then -- A question past the password: a code, a new password.
    return Column { align = "center", gap = 14,
      Text { prompt.text, size = 15, font = font, color = fg },
      field("answer", answer, "", { secret = prompt.kind == "secret", focus = true,
        submit = function(text) answer.value = "" greeter.answer(text) end }),
    }
  end
  if listed then
    return field("password", password, "Password", { secret = true, focus = true, submit = login })
  end
  return Column { align = "center", gap = 14,
    field("user", user, "User", { focus = user.value == "", submit = function() callia.focus("password") end }),
    field("password", password, "Password", { secret = true, focus = user.value ~= "", submit = login }),
  }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  output = "focused",
  keyboard = "exclusive",
  namespace = "login",
  background = style.tone(0.02),
  -- Escape backs out of a question past the password; Up and Down move
  -- along the users (the password field keeps Left and Right).
  on_key = function(key)
    if key == "Escape" and greeter.busy then greeter.cancel() return true end
    if listed and not greeter.busy and (key == "Up" or key == "Down") then
      for i, u in ipairs(users) do
        if u.name == user.value then
          local next = users[i + (key == "Up" and -1 or 1)]
          if next then choose(next.name) end
          return true
        end
      end
    end
  end,

  -- One column, so nothing lies over anything else: the top row, the
  -- middle, the power buttons.
  Column {
    top_bar(),

    Box { -- The middle: what's left between the two rows, its column centred in it.
      grow = 1, self = "stretch",
      Column {
        align = "center", gap = 6,
        enter = { opacity = 0, translate_y = 24 },
        animate = { opacity = soft, translate_y = style.slide },

        Text {
          function() return clock.format(config.clock_format or "%H:%M") end,
          size = 88, font = font, color = fg, bold = true,
        },
        Text {
          function() return clock.format(config.date_format or "%A, %d %B") end,
          size = 20, font = font, color = style.on_variant,
        },
        Box { height = 36 },

        listed and (function()
          local cards = { gap = 12, align = "start" }
          for i, u in ipairs(users) do cards[i] = user_card(u) end
          return Row(cards)
        end)() or nil,
        listed and Box { height = 8 } or nil,

        Column {
          id = "card",
          align = "center", gap = 14,
          translate_x = function() return shake.value end,
          animate = { translate_x = spring { stiffness = 1400, damping = 9 } },

          password_area,

          Text {
            status, size = 14, font = font,
            color = function() return greeter.error and style.danger or style.on_variant end,
            animate = { color = soft },
          },
          function()
            if not greeter.capslock then return nil end
            return Row { id = "caps", gap = 6, align = "center",
              enter = { opacity = 0 }, exit = { opacity = 0 }, animate = { opacity = soft },
              Icon { icons.caps, size = 16, color = style.on_variant },
              Text { "Caps Lock is on", size = 13, font = font, color = style.on_variant },
            }
          end,
        },
      },
    },

    Row {
      self = "end", padding = 20, gap = 6,
      power_button("suspend", "Suspend"),
      power_button("reboot", "Restart"),
      power_button("poweroff", "Shut down"),
    },
  },
}
