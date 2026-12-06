-- The password dialog for polkit: when pkexec, or anything else asking
-- polkit for root, needs a password, callia (the session's polkit agent)
-- asks here. polkit's helper checks it; nothing is kept.
--
--   Enter       answer
--   Escape      cancel

local ui = require "ui"

local icons = { lock = "\u{f033e}", shield = "\u{f0565}", account = "\u{f0004}", warning = "\u{f0026}" }

local typed = state("")
-- A new question starts the field empty.
callia.on_change(function() local r = polkit.request return r and r.serial end,
                 function() typed.value = "" end)

local function answer()
  local r = polkit.request
  if r and r.prompt and not r.busy then polkit.respond(typed.value) end
  typed.value = ""
end

local function cancel()
  typed.value = ""
  polkit.cancel()
end

-- "Password: " as "Password".
local function placeholder(prompt)
  local text = (prompt or ""):gsub("^%s+", ""):gsub("[%s:]+$", "")
  return text ~= "" and text or "Password"
end

local function card(r)
  local busy = r.busy or not r.prompt
  return Column {
    id = "polkit-card",
    on_click = function() end, -- Clicks on the card stay on it.
    cursor = "default",
    width = 420, padding = { 28, 24, 20, 24 }, gap = 16, radius = style.round(28), align = "stretch",
    background = style.container, border = 1, border_color = style.outline, shadow = style.shadow_high,
    enter = { opacity = 0, scale = 0.94 }, exit = { opacity = 0, scale = 0.96 },
    animate = { opacity = ease { duration = 0.18 }, scale = style.quick },

    Box {
      self = "center", width = 56, height = 56, radius = style.round(28),
      background = callia.alpha(style.primary, 0.16),
      Icon { icons.shield, size = 28, color = style.primary },
    },
    Column {
      gap = 6, align = "center",
      ui.text("Password needed", { size = 22, weight = "bold" }),
      ui.text(r.message, { size = 14, color = style.on_variant, wrap = true, max_width = 372 }),
    },
    -- What's asking: pkexec's command line, say.
    r.command and Box {
      padding = { 8, 12 }, radius = style.round(12), background = style.container_high,
      Text { r.command, font = theme.font, size = 12, color = style.on_surface, wrap = true, max_width = 346,
             max_lines = 3 },
    } or Box { height = 0 },
    Row {
      gap = 10,
      Box {
        width = 28, height = 28, radius = style.round(14), background = callia.alpha(style.primary, 0.16),
        ui.text((r.real_name ~= "" and r.real_name or r.user):sub(1, 1):upper(),
                { size = 13, weight = "bold", color = style.primary }),
      },
      ui.text(r.real_name ~= "" and r.real_name or r.user, { size = 14, weight = "semibold" }),
      r.real_name ~= r.user and ui.text(r.user, { size = 13, color = style.on_variant }) or nil,
    },
    Row {
      id = "polkit-field:" .. r.serial,
      height = 48, padding = { 0, 16 }, radius = style.round(14), cursor = "text",
      background = style.container_high,
      border = 2, border_color = r.error and style.danger or style.primary,
      animate = { border_color = style.soft },
      Input {
        id = "polkit-input:" .. r.serial, grow = 1, focus = true, secret = not r.echo,
        value = typed.value, placeholder = busy and "Checking…" or placeholder(r.prompt),
        font = style.font, size = 15, color = style.on_surface, placeholder_color = style.on_variant,
        on_change = function(text) typed.value = text end,
        on_submit = answer,
      },
    },
    (r.error or r.info) and Row {
      gap = 8,
      Icon { icons.warning, size = 16, color = r.error and style.danger or style.on_variant },
      ui.text(r.error or r.info, { size = 13, color = r.error and style.danger or style.on_variant,
                                   wrap = true, max_width = 340 }),
    } or Box { height = 0 },
    Row {
      gap = 8, justify = "end",
      ui.button { "Cancel", kind = "text", on_click = cancel },
      ui.button { busy and "Checking…" or "Continue", kind = "filled", on_click = answer },
    },
  }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = -1,
  output = "focused",
  keyboard = "exclusive",
  namespace = "callia-polkit",
  visible = function() return polkit.request ~= nil end,
  on_key = function(key)
    if key == "Escape" then cancel() return true end
    return false
  end,

  Box {
    id = "polkit-scrim",
    self = "stretch",
    background = "#00000080",
    enter = { opacity = 0 }, exit = { opacity = 0 },
    animate = { opacity = ease { duration = 0.22 } },
  },
  Column {
    self = "stretch", align = "center", justify = "center", cursor = "default",
    function()
      local r = polkit.request
      if not r then return Box { height = 0 } end
      return card(r)
    end,
  },
}
