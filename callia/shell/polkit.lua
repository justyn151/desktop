-- The password dialog for polkit: when pkexec, or anything else asking
-- polkit for root, needs a password, callia (the session's polkit agent)
-- asks here. polkit's helper checks it; nothing is kept.
--
--   Enter       answer
--   Escape      cancel

local ui = require "ui"
local modal = ui.motion("modal") -- How it opens and closes.

local icons = { lock = "lock", shield = "shield", account = "account_circle", warning = "warning" }

local typed = state("")
-- The badge's turns while the password is checked.
local turns = state(0)
callia.every(0.6, function()
  local r = polkit.request
  if r and (r.busy or not r.prompt) then turns.value = turns.value + 1 end
end)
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
    background = style.container, shadow = style.shadow_high,
    enter = modal.enter, exit = modal.exit, animate = modal.animate,

    -- The shield in a cookie, turning while polkit checks the password; a
    -- wrong one turns it red.
    function()
      local turning = busy and turns.value * 40 or 0
      return Box {
        self = "center", width = 64, height = 64, justify = "center", align = "center",
        shape = busy and "cookie9" or "cookie6",
        background = r.error and style.danger_container or style.primary_container,
        rotation = turning,
        animate = { shape = style.morph, background = style.soft, rotation = ease { duration = 0.6, curve = "linear" } },
        Icon { icons.shield, size = 30, fill = 1, rotation = -turning,
               animate = { rotation = ease { duration = 0.6, curve = "linear" } },
               color = r.error and style.on_danger_container or style.on_primary_container },
      }
    end,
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
        width = 28, height = 28, radius = style.round(14), justify = "center", align = "center",
        background = style.secondary_container,
        ui.text((r.real_name ~= "" and r.real_name or r.user):sub(1, 1):upper(),
                { size = 13, weight = "bold", color = style.on_secondary_container }),
      },
      ui.text(r.real_name ~= "" and r.real_name or r.user, { size = 14, weight = "semibold" }),
      r.real_name ~= r.user and ui.text(r.user, { size = 13, color = style.on_variant }) or nil,
    },
    -- A wrong password asks again: the new question's field shakes in.
    Row(ui.shake({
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
    }, r.error ~= nil)),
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

  ui.scrim {},
  Column {
    self = "stretch", align = "center", justify = "center", cursor = "default",
    function()
      local r = polkit.request
      if not r then return Box { height = 0 } end
      return card(r)
    end,
  },
}
