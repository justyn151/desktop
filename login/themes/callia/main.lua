-- login's default theme: the desktop's look, laid out as SDDM's usual
-- screen, and changed through theme.conf's options alone. A clock, the
-- users as a row of avatars (the last one to log in chosen), the chosen
-- user's password, a Caps Lock warning, an error that shakes; the corners
-- hold the machine's name, the battery, the keyboard layout, the session
-- and the power buttons, as the options say. It runs as the greeter user,
-- in a sandbox: `greeter` is how it logs anyone in, and it can't run
-- programs or read files.

local config = greeter.config

-- An option, or its default when it's unset or empty.
local function option(name, default)
  local value = config[name]
  if value == nil or value == "" then return default end
  return value
end

-- A comma-separated option as a list.
local function list(name, default)
  local items = {}
  for item in tostring(option(name, default)):gmatch("[^,%s]+") do items[#items + 1] = item end
  return items
end

local function choice(name, default, allowed)
  local value = option(name, default)
  for _, a in ipairs(allowed) do
    if a == value then return value end
  end
  return default
end

local function number(name, default)
  return tonumber(option(name, default)) or default
end

local font = option("font", style.font)
local text_size = number("text_size", 15)
local roundness = number("roundness", 1)
local quick, soft = style.quick, style.soft
local function round(r) return r * roundness end

-- Material Symbols, by name.
local icons = {
  session = "desktop_windows", keyboard = "keyboard", chevron = "expand_more", check = "check",
  suspend = "bedtime", reboot = "restart_alt", poweroff = "power_settings_new", caps = "keyboard_capslock",
  battery = "battery_full", charging = "battery_charging_full", go = "arrow_forward",
}

-- The users, once: who's there doesn't change while the screen is up.
local users = greeter.users
local users_mode = choice("users", "avatars", { "avatars", "list", "name" })
local listed = greeter.list_users and #users > 0 and users_mode ~= "name"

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
local shake = state(0)  -- The fields' offset, sprung back to 0: a shake.
local switch = state(0) -- The same for a user changing, with switch = slide.
local dip = state(1)    -- The fields' opacity, dipped for switch = fade.
local menu = state(nil) -- "session" or "layout" while its menu is open.

-- The colours: Material 3's scheme grown from one seed, as the desktop's
-- is: the chosen user's accent (when they share their colours), the
-- desktop's, or accent_color; dark or light as mode says.
local palette_mode = choice("palette", "user", { "desktop", "user", "fixed" })
local dark = choice("mode", "dark", { "dark", "light" }) == "dark"
local desktop_seed = theme.primary or style.primary

local palettes = {}
local function make(seed)
  local s = callia.scheme(seed, dark)
  -- The names the theme draws with.
  s.bg, s.fg, s.accent, s.on_accent, s.danger = s.surface, s.on_surface, s.primary, s.on_primary, s.error
  s.variant = s.on_surface_variant
  s.container, s.container_high = s.surface_container, s.surface_container_high
  s.outline = s.outline_variant
  s.hover = callia.alpha(s.on_surface, 0.08)
  s.clear = callia.alpha(s.on_surface, 0)
  s.glass = callia.alpha(s.surface_container, 0.55)
  s.tone = function(level) return callia.mix(s.surface, s.on_surface, level) end
  return s
end

local function colors()
  local seed, key = desktop_seed, "desktop"
  if palette_mode == "fixed" then
    seed, key = option("accent_color", desktop_seed), "fixed"
  elseif palette_mode == "user" then
    local person = find_user(user.value)
    local p = person and person.palette
    local shared = p and (p.primary or p.accent or p.highlight)
    if shared then seed, key = shared, "user:" .. person.name end
  end
  if not palettes[key] then palettes[key] = make(seed) end
  return palettes[key]
end

-- A colour as a binding, so it follows the chosen user's palette.
local function C(name) return function() return colors()[name] end end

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

local switch_mode = choice("switch", "fade", { "fade", "slide", "none" })

local function index_of(name)
  for i, u in ipairs(users) do
    if u.name == name then return i end
  end
  return 0
end

local function choose(name)
  if greeter.busy or user.value == name then return end
  local forward = index_of(name) > index_of(user.value)
  user.value, password.value = name, ""
  session.value = session_of(name)
  if switch_mode == "slide" then
    switch.value = forward and 40 or -40
    callia.after(0.03, function() switch.value = 0 end)
  elseif switch_mode == "fade" then
    dip.value = 0.2
    callia.after(0.05, function() dip.value = 1 end)
  end
  callia.focus("password")
end

-- Each failure shakes the fields.
if option("shake", true) == true then
  callia.on_change(function() return greeter.failures end, function(now, before)
    if before and now > before then
      shake.value = 28
      callia.after(0.05, function() shake.value = 0 end)
    end
  end)
end

-- Going into the session: callia waits for it before it goes.
local leave = choice("leave", "fade", { "fade", "zoom", "none" })
local leave_time = number("leave_time", 0.4)
if leave ~= "none" then greeter.leave_after(leave_time) end

local function login()
  if greeter.busy then return end
  if user.value == "" then return callia.focus("user") end
  greeter.login(user.value, password.value, session.value)
  password.value = ""
end

-- The background ------------------------------------------------------

local background = choice("background", "user", { "color", "gradient", "image", "folder", "user" })
local fallback = choice("background_fallback", "color", { "color", "gradient", "image", "folder" })
local folder = {}
if background == "folder" or (background == "user" and fallback == "folder") then
  folder = greeter.images(option("folder", "/usr/share/backgrounds"))
end
local interval = math.max(5, number("interval", 60))

-- The picture to show, or nil for a colour or a gradient.
local function picture(mode)
  if mode == "user" then
    local person = find_user(user.value)
    if person and person.wallpaper then return person.wallpaper end
    return picture(fallback)
  elseif mode == "image" then
    return option("image", nil)
  elseif mode == "folder" and #folder > 0 then
    return folder[math.floor(clock.time() / interval) % #folder + 1]
  end
end

-- The decoded picture showing now, if any (nil while it decodes).
local function shown()
  local path = picture(background)
  return path and greeter.image(path)
end

local function backdrop(layers)
  local gradient = background == "gradient" or (background ~= "color" and fallback == "gradient")
  local from, to = option("gradient_from", nil), option("gradient_to", nil)
  layers[#layers + 1] = Box {
    self = "stretch",
    background = function() return option("color", colors().tone(0.02)) end,
    gradient = gradient and function()
      local p = colors()
      return { from or p.tone(0.08), to or callia.mix(p.bg, p.accent, 0.3), angle = number("gradient_angle", 120) }
    end or nil,
    animate = { background = ease { duration = 0.6 } },
  }
  local blur = option("blur", false) == true
  layers[#layers + 1] = function()
    local image = shown()
    if not image then return nil end
    local source = blur and image.soft or image.image
    return Image {
      source, id = "background:" .. source, fit = "cover", self = "stretch",
      enter = { opacity = 0 }, exit = { opacity = 0 },
      animate = { opacity = ease { duration = 0.8 } },
    }
  end
  local dim, tint, amount = number("dim", 0.25), option("tint", nil), number("tint_amount", 0)
  if dim > 0 then
    layers[#layers + 1] = Box { self = "stretch", background = function() return callia.alpha(colors().scrim, math.min(dim, 1)) end }
  end
  if tint and amount > 0 then
    layers[#layers + 1] = Box { self = "stretch", background = callia.alpha(tint, math.min(amount, 1)) }
  end
end

-- Users ---------------------------------------------------------------

local function initials(person)
  local letters = {}
  for word in (person.real_name or person.name):gmatch("%S+") do
    letters[#letters + 1] = utf8.char(utf8.codepoint(word, 1))
    if #letters == 2 then break end
  end
  return table.concat(letters):upper()
end

local avatar_shape = choice("avatar_shape", "circle", { "circle", "rounded", "square", "cookie" })
local avatar_size = number("avatar_size", 96)

local function avatar_radius(size)
  if avatar_shape == "circle" or avatar_shape == "cookie" then return size / 2 end
  if avatar_shape == "rounded" then return round(size * 0.22) end
  return 0
end

-- A user's picture, or their initials on the accent.
local function avatar(person, size)
  local radius = avatar_radius(size)
  if person.avatar then
    return Image { person.avatar, width = size, height = size, fit = "cover", radius = radius }
  end
  -- Initials: on the primary container, in a cookie when avatar_shape says
  -- (a picture stays round: pictures clip to the rounded rectangle).
  return Box {
    width = size, height = size, radius = radius, justify = "center", align = "center",
    shape = avatar_shape == "cookie" and "cookie9" or nil,
    background = C("primary_container"),
    animate = { background = soft },
    Text { initials(person), size = size * 0.36, font = font, weight = 700, color = C("on_primary_container") },
  }
end

local function user_card(person)
  local chosen = function() return user.value == person.name end
  return Column {
    id = "user-" .. person.name, align = "center", gap = 10, padding = 10, radius = round(20),
    opacity = function() return chosen() and 1 or 0.55 end,
    scale = function() return chosen() and 1 or 0.86 end,
    hovered = { background = C("hover") },
    animate = { opacity = soft, scale = quick, background = soft },
    on_click = function() choose(person.name) end,
    Box {
      padding = 3, radius = avatar_radius(avatar_size + 6),
      border = 3, border_color = function() return chosen() and colors().accent or colors().clear end,
      animate = { border_color = soft },
      avatar(person, avatar_size),
    },
    Text { person.real_name, size = text_size, font = font, color = C("fg"),
      max_width = avatar_size + 54, max_lines = 1 },
  }
end

local function user_row(person)
  local chosen = function() return user.value == person.name end
  return Row {
    id = "user-" .. person.name, width = 300, height = 52, padding = { 0, 10 }, gap = 12, align = "center",
    radius = round(16),
    background = function() return chosen() and colors().secondary_container or colors().clear end,
    hovered = { background = C("hover") },
    animate = { background = soft },
    on_click = function() choose(person.name) end,
    avatar(person, 34),
    Text { person.real_name, size = text_size, font = font, color = C("fg"), grow = 1, max_lines = 1 },
  }
end

local function user_picker()
  if not listed then return nil end
  local items = { gap = users_mode == "list" and 4 or 12, align = "start" }
  for i, u in ipairs(users) do items[i] = users_mode == "list" and user_row(u) or user_card(u) end
  return users_mode == "list" and Column(items) or Row(items)
end

-- Fields and menus ----------------------------------------------------

-- The login button's turns while it checks.
local turns = state(0)
callia.every(0.6, function() if greeter.busy then turns.value = turns.value + 1 end end)

-- A field: Material 3's filled pill on the high container, the danger
-- colour around it after a failure. With options.go, a round button at its
-- end logs in: a circle, a turning cookie while it checks.
local function field(id, value, placeholder, options)
  return Row {
    id = id .. "-box",
    width = 320, height = 56, radius = round(28), padding = { 0, options.go and 8 or 22, 0, 22 }, align = "center",
    background = C("container_high"),
    border = function() return greeter.error and id ~= "user" and 2 or 0 end,
    border_color = function() return greeter.error and id ~= "user" and colors().danger or colors().clear end,
    animate = { border_color = soft, background = soft },
    Input {
      id = id, grow = 1, size = text_size + 1, font = font, color = C("fg"),
      placeholder = placeholder, placeholder_color = C("variant"),
      value = function() return value.value end,
      secret = options.secret, focus = options.focus,
      on_change = function(text) value.value = text end,
      on_submit = options.submit,
    },
    options.go and function()
      local busy = greeter.busy
      local turn = busy and turns.value * 50 or 0
      return Box {
        id = id .. "-go", width = 42, height = 42, justify = "center", align = "center", cursor = "pointer",
        shape = busy and "cookie9" or "circle", rotation = turn,
        background = C("primary"),
        hovered = { scale = 1.06 }, pressed = { scale = 0.9 },
        animate = { shape = style.morph, scale = quick, background = soft,
                    rotation = ease { duration = 0.6, curve = "linear" } },
        on_click = function() options.submit(value.value) end,
        Icon { icons.go, size = 22, weight = 600, color = C("on_primary"), rotation = -turn,
               animate = { rotation = ease { duration = 0.6, curve = "linear" } } },
      }
    end or false,
  }
end

local function status()
  if greeter.busy and not greeter.prompt then return "Logging in…" end
  return greeter.error or greeter.message or ""
end

-- A chip with its menu beside it while open: below it in the top corners,
-- above it in the bottom ones.
local function chip(name, icon, label, items, place)
  return Box {
    Row {
      id = name .. "-chip", height = 40, padding = { 0, 12, 0, 14 }, gap = 8, align = "center",
      radius = round(20), background = C("container_high"),
      hovered = { background = C("secondary_container") }, pressed = { scale = 0.96 },
      animate = { background = soft },
      on_click = function() menu.value = menu.value ~= name and name or nil end,
      Icon { icon, size = 16, color = C("variant") },
      Text { label, size = text_size - 1, font = font, color = C("fg") },
      Icon { icons.chevron, size = 16, color = C("variant") },
    },
    function()
      if menu.value ~= name then return nil end
      local p = colors()
      local rows = {}
      for i, entry in ipairs(items()) do
        rows[i] = Row {
          id = name .. "-item-" .. i, height = 36, padding = { 0, 12 }, gap = 10, align = "center",
          radius = round(12), hovered = { background = p.hover },
          background = entry.chosen and p.secondary_container or nil,
          on_click = function() menu.value = nil entry.pick() end,
          Box { width = 16, entry.chosen and Icon { icons.check, size = 16, color = p.accent } or nil },
          Text { entry.label, size = text_size - 1, font = font, color = p.fg },
        }
      end
      rows.id, rows.place = name .. "-menu", place
      rows.on_close = function() menu.value = nil end
      rows.min_width = 200
      rows.padding, rows.gap, rows.radius = 6, 2, round(16)
      rows.background = p.surface_container
      rows.shadow = style.shadow_high
      rows.enter = { opacity = 0, translate_y = place == "above" and 4 or -4 }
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

local function power_button(name, label)
  local power = greeter.power
  if not power["can_" .. name] then return nil end
  return Column {
    id = "power-" .. name, align = "center", gap = 6, padding = { 8, 10 }, radius = round(14),
    hovered = { background = C("hover") }, animate = { background = soft },
    on_click = function() power[name]() end,
    Box {
      width = 48, height = 48, radius = round(24), justify = "center", align = "center",
      background = C("container_high"),
      Icon { icons[name], size = 22, color = C("fg") },
    },
    Text { label, size = text_size - 3, font = font, color = C("variant") },
  }
end

local function greeting()
  local person = find_user(user.value)
  local text = option("greeting", "")
  if text == "" or not person then return "" end
  return (text:gsub("%%([nu%%])", function(code)
    if code == "n" then return person.real_name end
    if code == "u" then return person.name end
    return "%"
  end))
end

-- One thing the options can put in the middle or a corner. `big` is the
-- middle's size; `place` is where a menu opens.
local function item(name, big, place)
  if name == "clock" then
    -- Google Sans Flex's narrow, rounded digits, unless clock_font says.
    local own = option("clock_font", nil)
    return Text {
      function() return clock.format(option("clock_format", "%H:%M")) end,
      size = big and number("clock_size", 88) or text_size + 3,
      font = own or font, color = big and C("primary") or C("fg"),
      weight = not own and 700 or nil, stretch = not own and 62 or nil, round = not own and 100 or nil,
      bold = own and true or nil,
    }
  elseif name == "date" then
    return Text {
      function() return clock.format(option("date_format", "%A, %d %B")) end,
      size = big and number("date_size", 20) or text_size, font = font, color = C("variant"),
    }
  elseif name == "hostname" then
    return Text { greeter.hostname or "", size = big and text_size + 3 or text_size, font = font, color = C("variant") }
  elseif name == "greeting" then
    return Text { greeting, size = big and text_size + 5 or text_size, font = font, color = C("fg") }
  elseif name == "battery" then
    return function()
      if not battery.present then return nil end
      return Row { gap = 6, align = "center", padding = { 0, 8 },
        Icon { battery.charging and icons.charging or icons.battery, size = 16, color = C("variant") },
        Text { battery.percent .. "%", size = text_size - 1, font = font, color = C("variant") },
      }
    end
  elseif name == "layout" then
    return function()
      local layouts = greeter.layouts
      if #layouts < 2 then return nil end
      return chip("layout", icons.keyboard, layouts[greeter.layout] or "", layout_items, place)
    end
  elseif name == "session" then
    return function()
      if #greeter.sessions < 2 then return nil end
      return chip("session", icons.session, session_name(session.value), session_items, place)
    end
  elseif name == "power" then
    return Row { gap = 6,
      power_button("suspend", "Suspend"),
      power_button("reboot", "Restart"),
      power_button("poweroff", "Shut down"),
    }
  end
end

local function corner(name, default, place)
  local row = { gap = 10, align = "center" }
  for _, what in ipairs(list(name, default)) do row[#row + 1] = item(what, false, place) end
  return Row(row)
end

local function edge(left, right, left_default, right_default, place)
  return Row {
    self = "stretch", padding = 20, align = "center",
    corner(left, left_default, place),
    Spacer {},
    corner(right, right_default, place),
  }
end

local function password_area()
  local prompt = greeter.prompt
  if prompt then -- A question past the password: a code, a new password.
    return Column { align = "center", gap = 14,
      Text { prompt.text, size = text_size, font = font, color = C("fg") },
      field("answer", answer, "", { secret = prompt.kind == "secret", focus = true,
        submit = function(text) answer.value = "" greeter.answer(text) end }),
    }
  end
  local secret = option("password_placeholder", "Password")
  if listed then
    return field("password", password, secret, { secret = true, focus = true, submit = login, go = true })
  end
  return Column { align = "center", gap = 14,
    field("user", user, option("user_placeholder", "User"),
      { focus = user.value == "", submit = function() callia.focus("password") end }),
    field("password", password, secret, { secret = true, focus = user.value ~= "", submit = login, go = true }),
  }
end

-- The middle ----------------------------------------------------------

local entrances = {
  rise = { opacity = 0, translate_y = 24 }, fade = { opacity = 0 }, scale = { opacity = 0, scale = 0.94 },
}

local function middle()
  local column = {
    align = "center", gap = 6,
    enter = entrances[option("entrance", "rise")],
    animate = { opacity = soft, translate_y = style.slide, scale = style.slide },
  }
  local function add(widget) if widget then column[#column + 1] = widget end end
  for _, what in ipairs(list("middle", "clock, date")) do add(item(what, true, "below")) end
  if #column > 0 then add(Box { height = 36 }) end
  add(user_picker())
  if listed then add(Box { height = 8 }) end
  add(Column {
    id = "card",
    align = "center", gap = 14,
    translate_x = function() return shake.value + switch.value end,
    opacity = function() return dip.value end,
    animate = { translate_x = spring { stiffness = 1400, damping = 9 }, opacity = ease { duration = 0.25 } },

    password_area,

    Text {
      status, size = text_size - 1, font = font,
      color = function() return greeter.error and colors().danger or colors().variant end,
      animate = { color = soft },
    },
    function()
      if not greeter.capslock then return nil end
      return Row { id = "caps", gap = 6, align = "center",
        enter = { opacity = 0 }, exit = { opacity = 0 }, animate = { opacity = soft },
        Icon { icons.caps, size = 16, color = C("variant") },
        Text { "Caps Lock is on", size = text_size - 2, font = font, color = C("variant") },
      }
    end,
  })

  if option("glass", false) ~= true then return Column(column) end
  -- On frosted glass: the picture behind it blurred, under a tint.
  column.padding = 36
  local radius = round(32)
  return Box {
    radius = radius,
    Box {
      self = "stretch",
      function()
        local image = shown()
        if not image or not image.soft then return nil end
        return Image { image.soft, id = "glass:" .. image.soft, fit = "screen", self = "stretch", radius = radius,
          enter = { opacity = 0 }, animate = { opacity = soft } }
      end,
      Box { self = "stretch", radius = radius, background = C("glass"), border = 1, border_color = C("outline"),
        animate = { background = soft } },
    },
    Column(column),
  }
end

local position = choice("position", "center", { "center", "left", "right" })

local root = {
  layer = "overlay",
  anchor = "fill",
  output = "focused",
  keyboard = "exclusive",
  namespace = "login",
  -- Escape backs out of a question past the password; Up and Down move
  -- along the users (the password field keeps Left and Right).
  on_key = function(key)
    if key == "Escape" and greeter.busy then greeter.cancel() return true end
    if listed and not greeter.busy and (key == "Up" or key == "Down") then
      local next = users[index_of(user.value) + (key == "Up" and -1 or 1)]
      if next then choose(next.name) end
      return true
    end
  end,
}
backdrop(root)

-- One column over the background, so nothing lies over anything else:
-- the top edge, the middle, the bottom edge. Going into the session, it
-- fades (or zooms) out.
local middle_row = { grow = 1, self = "stretch", align = "center", padding = { 0, 96 } }
if position ~= "left" then middle_row[#middle_row + 1] = Spacer {} end
middle_row[#middle_row + 1] = middle()
if position ~= "right" then middle_row[#middle_row + 1] = Spacer {} end

root[#root + 1] = Column {
  opacity = function() return greeter.leaving and leave ~= "none" and 0 or 1 end,
  scale = function() return greeter.leaving and leave == "zoom" and 1.06 or 1 end,
  animate = { opacity = ease { duration = leave_time }, scale = ease { duration = leave_time } },

  edge("top_left", "top_right", "hostname", "battery, layout, session", "below"),
  Row(middle_row),
  edge("bottom_left", "bottom_right", "", "power", "above"),
}
return Layer(root)
