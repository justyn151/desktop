-- The launcher: Super+D (`caliv msg launcher toggle`) opens a search over
-- the desktop's applications and the commands on PATH. Type to filter,
-- Enter opens the selected one, Shift+Enter runs what's typed as a command,
-- Escape or a click outside closes it.
--
--   Up, Down, Ctrl+P, Ctrl+N, Ctrl+J   move the selection (Page Up/Down by a page)
--   Tab                                put the selected name in the search
--   Ctrl+U                             clear the search

local font = theme.sans -- caliv.conf's [font] sans
local rows = 7          -- How many results show before it scrolls.
local row_height = 56

local function tone(level) return caliv.mix(theme.background, theme.foreground, level) end
local surface = caliv.alpha(tone(0.05), 0.98)
local container = tone(0.10)
local on_surface = theme.foreground
local on_variant = caliv.alpha(theme.foreground, 0.62)
local primary = theme.accent
local selected_bg = caliv.alpha(theme.accent, 0.16)
local layer_hover = caliv.alpha(theme.foreground, 0.06)
local clear = caliv.alpha(theme.foreground, 0)

local icons = { search = "\u{f0349}", close = "\u{f0156}", console = "\u{f018d}", enter = "\u{f0311}" }

local open = state(false)
local query = state("")
local selected = state(1)
local message = state(nil) -- Why the last launch failed.

local function search() return apps.search(query.value, { limit = 60 }) end

local function close() open.value = false end

local function show()
  apps.refresh()
  query.value, selected.value, message.value = "", 1, nil
  open.value = true
end

caliv.on_message(function(what)
  if what == "toggle" then
    if open.value then close() else show() end
  elseif what == "show" then
    show()
  elseif what == "hide" then
    close()
  end
end)

local function launch(result)
  if not result then return end
  local ok, why = apps.launch(result.id)
  if ok then close() else message.value = why end
end

local function run_typed()
  if query.value == "" then return end
  local ok, why = apps.run(query.value)
  if ok then close() else message.value = why end
end

local function move(by)
  local list = search()
  if #list == 0 then return end
  selected.value = math.max(1, math.min(#list, selected.value + by))
end

local function on_key(key, mods)
  local ctrl = mods.ctrl
  if key == "Escape" then close()
  elseif key == "Return" and mods.shift then run_typed()
  elseif key == "Return" then launch(search()[selected.value])
  elseif key == "Down" or (ctrl and (key == "n" or key == "j")) then move(1)
  elseif key == "Up" or (ctrl and key == "p") then move(-1)
  elseif key == "Page_Down" then move(rows)
  elseif key == "Page_Up" then move(-rows)
  elseif key == "Tab" then
    local result = search()[selected.value]
    if result then query.value = result.name end
  elseif ctrl and key == "u" then query.value = ""
  else return false
  end
  return true
end

-- An app's icon, or its first letter in a tinted square.
local function icon(result)
  if result.icon then
    return Image { result.icon, width = 34, height = 34 }
  end
  local letter = result.command and icons.console or (result.name:match("[%w]") or "?"):upper()
  return Box {
    width = 36, height = 36, radius = 12,
    background = caliv.alpha(primary, 0.18),
    result.command and Icon { letter, size = 18, color = primary }
      or Text { letter, font = font .. ":bold", size = 16, color = primary },
  }
end

local function subtitle(result)
  if result.command then return "Command" end
  if result.terminal then return (result.generic and (result.generic .. " · ") or "") .. "Terminal" end
  return result.generic
end

local function row(result, index)
  local chosen = index == selected.value
  local sub = subtitle(result)
  return Row {
    id = "r" .. result.id,
    height = row_height, radius = 18, padding = { 0, 12 }, gap = 14,
    background = chosen and selected_bg or clear,
    hovered = not chosen and { background = layer_hover } or nil,
    animate = { background = ease { duration = 0.14 } },
    on_click = function() launch(result) end,
    icon(result),
    Column {
      grow = 1, gap = 1,
      Text { result.name, font = font .. ":semibold", size = 15, color = on_surface },
      sub and Text { sub, font = font, size = 12, color = on_variant } or nil,
    },
    chosen and Icon { icons.enter, size = 16, color = caliv.alpha(primary, 0.8),
                      enter = { opacity = 0, translate_x = -6 } } or nil,
  }
end

local function results()
  local list = search()
  if #list == 0 then
    return Column {
      id = "empty", padding = { 28, 0 }, gap = 6, align = "center",
      enter = { opacity = 0 },
      Text { query.value == "" and "No applications" or "No matches", font = font .. ":semibold", size = 15,
             color = on_surface },
      query.value ~= "" and Text { "Shift+Enter runs \u{201c}" .. query.value .. "\u{201d}", font = font,
                                   size = 12, color = on_variant } or nil,
    }
  end
  local items = {}
  for i, result in ipairs(list) do items[i] = row(result, i) end
  local chosen = list[math.min(selected.value, #list)]
  return Scroll {
    id = "results",
    max_height = rows * row_height + (rows - 1) * 2,
    follow = chosen and ("r" .. chosen.id) or nil,
    -- Room on the right for the scrollbar, when there is one.
    List { gap = 2, padding = #list > rows and { 0, 12, 0, 0 } or 0, items },
  }
end

local function key_cap(label)
  return Box {
    height = 20, padding = { 0, 6 }, radius = 6, background = container,
    Text { label, font = font .. ":semibold", size = 11, color = on_variant },
  }
end

local function footer()
  local _, total = search()
  return Row {
    id = "footer", height = 28, padding = { 0, 8 }, gap = 6,
    message.value and Text { message.value, font = font, size = 12, color = theme.urgent }
      or Text { total == 1 and "1 result" or (total .. " results"), font = font, size = 12, color = on_variant },
    Spacer {},
    key_cap("\u{21b5}"), Text { "open", font = font, size = 11, color = on_variant },
    Box { width = 6 },
    key_cap("\u{21e7}\u{21b5}"), Text { "run", font = font, size = 11, color = on_variant },
    Box { width = 6 },
    key_cap("esc"), Text { "close", font = font, size = 11, color = on_variant },
  }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = -1,
  output = "focused",
  keyboard = "exclusive",
  namespace = "caliv-launcher",
  visible = function() return open.value end,
  on_key = on_key,

  -- The scrim: dims the screen.
  Box {
    id = "scrim",
    self = "stretch",
    background = "#00000059",
    enter = { opacity = 0 }, exit = { opacity = 0 },
    animate = { opacity = ease { duration = 0.22 } },
  },

  -- Over the scrim, so a click anywhere but the card closes.
  Column {
    self = "stretch", align = "center", padding = { 120, 0, 0, 0 },
    on_click = close,
    cursor = "default",
    Column {
      id = "card",
      on_click = function() end, -- Clicks on the card stay on it.
      cursor = "default",
      width = 640, padding = 12, gap = 8, radius = 28,
      background = surface,
      border = 1, border_color = caliv.alpha(on_surface, 0.07),
      shadow = { y = 14, blur = 44, color = "#00000070" },
      clip = true,
      -- Grows from its top edge on opening, and shrinks back on closing.
      origin_y = 0,
      enter = { opacity = 0, scale = 0.94, translate_y = -14 },
      exit = { opacity = 0, scale = 0.95, translate_y = -10 },
      animate = {
        opacity = ease { duration = 0.2, curve = "out" },
        scale = spring { stiffness = 380, damping = 30 },
        translate_y = spring { stiffness = 380, damping = 30 },
        height = spring { stiffness = 420, damping = 38 },
      },

      -- The search field.
      Row {
        id = "field",
        height = 52, radius = 26, padding = { 0, 18 }, gap = 12,
        background = container,
        Icon { icons.search, size = 20, color = on_variant },
        Input {
          id = "query",
          grow = 1, size = 16, font = font,
          value = function() return query.value end,
          placeholder = "Search apps and commands",
          focus = true,
          on_change = function(text)
            query.value, selected.value, message.value = text, 1, nil
          end,
        },
        function()
          if query.value == "" then return nil end
          return Box {
            id = "clear", width = 28, height = 28, radius = 14,
            hovered = { background = layer_hover },
            enter = { opacity = 0, scale = 0.6 },
            animate = { scale = spring { stiffness = 500, damping = 28 } },
            on_click = function() query.value = "" end,
            Icon { icons.close, size = 16, color = on_variant },
          }
        end,
      },

      results,
      footer,
    },
  },
}
