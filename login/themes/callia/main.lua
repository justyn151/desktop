-- login's default theme: the desktop's look, from the same `style` as
-- callia's shell. A clock, the user's name, a password field and an error
-- that shakes. It runs as the greeter user, in a sandbox: `greeter` is how
-- it logs anyone in, and it can't run programs or read files.

local config = greeter.config
local fg = theme.foreground
local font = style.font

local user = state(greeter.user or "")
local password = state("")
local answer = state("")
local shake = state(0) -- The card's offset, sprung back to 0: a shake.

-- Each failure shakes the card.
callia.on_change(function() return greeter.failures end, function(now, before)
  if before and now > before then
    shake.value = 28
    callia.after(0.05, function() shake.value = 0 end)
  end
end)

local function login()
  if greeter.busy then return end
  if user.value == "" then return callia.focus("user") end
  greeter.login(user.value, password.value)
  password.value = ""
end

local function field(id, value, placeholder, options)
  return Row {
    id = id .. "-box",
    width = 300, height = 48, radius = style.round(24), padding = { 0, 20 },
    background = style.container,
    border = 1,
    border_color = function()
      return greeter.error and id == "password" and style.danger or style.outline
    end,
    animate = { border_color = style.soft },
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

return Layer {
  layer = "overlay",
  anchor = "fill",
  output = "focused",
  keyboard = "exclusive",
  namespace = "login",
  background = style.tone(0.02),
  -- Escape backs out of a question past the password, to try again.
  on_key = function(key)
    if key == "Escape" and greeter.busy then greeter.cancel() return true end
  end,

  Column {
    self = "center", align = "center", gap = 6,
    enter = { opacity = 0, translate_y = 24 },
    animate = { opacity = style.soft, translate_y = style.slide },

    Text {
      function() return clock.format(config.clock_format or "%H:%M") end,
      size = 96, font = font, color = fg, bold = true,
    },
    Text {
      function() return clock.format(config.date_format or "%A, %d %B") end,
      size = 20, font = font, color = style.on_variant,
    },
      Box { height = 48 },

    Column {
      id = "card",
      align = "center", gap = 14,
      translate_x = function() return shake.value end,
      animate = { translate_x = spring { stiffness = 1400, damping = 9 } },

      function()
        local prompt = greeter.prompt
        if prompt then -- A question past the password: a code, a new password.
          return Column { align = "center", gap = 14,
            Text { prompt.text, size = 15, font = font, color = fg },
            field("answer", answer, "", { secret = prompt.kind == "secret", focus = true,
              submit = function(text) answer.value = "" greeter.answer(text) end }),
          }
        end
        return Column { align = "center", gap = 14,
          field("user", user, "User", { focus = user.value == "", submit = function() callia.focus("password") end }),
          field("password", password, "Password", { secret = true, focus = user.value ~= "", submit = login }),
        }
      end,

      Text {
        status, size = 14, font = font,
        color = function() return greeter.error and style.danger or style.on_variant end,
        animate = { color = style.soft },
      },
  },
  },

  Text {
    function() return greeter.hostname or "" end,
    self = "end", padding = 24, size = 13, font = font, color = style.on_variant,
  },
}
