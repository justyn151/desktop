-- The login screen's fallback, built into callia: what shows when the
-- theme in login.conf can't be found, can't load, or fails while it runs.
-- A name, a password and nothing that can go wrong; why the theme failed,
-- for whoever looks after the machine, along the bottom.

local fg, bg = "#e6e6e6", "#1c1c1f"
local dim, field_bg, red = "#9a9aa0", "#2a2a2f", "#ff7a7a"
local font = theme.sans

local user = state(greeter.user or "")
local password = state("")
local asked = state("") -- An answer to a question greetd asked past the password.

local function submit()
  if greeter.busy then return end
  local ok = greeter.login(user.value, password.value)
  password.value = ""
  if not ok then return end
end

local function field(id, value, placeholder, secret, focus, on_submit)
  return Row {
    width = 320, height = 44, radius = 8, background = field_bg, padding = { 0, 14 }, align = "center",
    Input {
      id = id, grow = 1, size = 16, font = font, color = fg, placeholder_color = dim,
      value = function() return value.value end,
      placeholder = placeholder, secret = secret, focus = focus,
      on_change = function(text) value.value = text end,
      on_submit = on_submit,
    },
  }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  output = "focused",
  keyboard = "exclusive",
  namespace = "login",
  background = bg,

  Column {
    align = "center", justify = "center", gap = 12,
    Text { function() return greeter.hostname or "" end, size = 22, font = font, color = fg },
    Box { height = 8 },
    function()
      local prompt = greeter.prompt
      if prompt then
        return Column { gap = 12, align = "center",
          Text { prompt.text, font = font, color = fg, size = 14 },
          field("answer", asked, "", prompt.kind == "secret", true, function(text)
            asked.value = ""
            greeter.answer(text)
          end),
        }
      end
      return Column { gap = 12, align = "center",
        field("user", user, "User", false, user.value == "", submit),
        field("password", password, "Password", true, user.value ~= "", submit),
      }
    end,
    Text {
      function()
        if greeter.busy and not greeter.prompt then return "Logging in…" end
        return greeter.error or greeter.message or " "
      end,
      size = 14, font = font,
      color = function() return greeter.error and red or dim end,
    },
  },

  Column {
    justify = "end", align = "center", padding = 24, gap = 4,
    function()
      local why = greeter.theme_error
      if not why then return nil end
      return Column { align = "center", gap = 4,
        Text { "The login theme failed, so this plain screen shows instead.", size = 13, font = font, color = dim },
        Text { why, size = 12, color = dim, wrap = true, max_width = 900, max_lines = 4 },
      }
    end,
  },
}
