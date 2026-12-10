-- The key bindings, as a sheet: livia.conf's [keys], read as it's saved,
-- each said in words and grouped (apps and the shell, windows, moving
-- around, arranging, workspaces, the hardware keys), the keys as caps.
-- Super + / (livia.conf) or `callia msg cheatsheet toggle`; type to find
-- one, Escape to close.

local ui = require "ui"
local keys = require "keys"
local modal = ui.motion("modal", { rise = -14 })

local function config_home()
  local v = os.getenv("XDG_CONFIG_HOME")
  if v and v:sub(1, 1) == "/" then return v end
  return (os.getenv("HOME") or "") .. "/.config"
end
local file = files.read(config_home() .. "/livia/livia.conf")

local open = state(false)
local query = state("")
callia.on_change(function() return open.value end, function(on) if on then ui.only("cheatsheet") end end)

callia.on_message(function(what)
  if what == "toggle" then open.value = not open.value
  elseif what == "show" then open.value = true
  elseif what == "hide" then open.value = false end
  if not open.value then query.value = "" end
end)

-- The bindings, in words, as Settings' Keys page has them (lib/keys.lua).
local groups = keys.groups
local function bindings() return keys.folded(file.value or "") end

local function keycap(text)
  return Box { height = 26, min_width = 26, padding = { 0, 8 }, radius = style.round(8), justify = "center",
               align = "center", background = style.container_high,
               ui.text(text, { size = 12, weight = "semibold", color = style.on_surface }) }
end

local function line(b, i)
  local keys = { gap = 4, align = "center" }
  for k, c in ipairs(b.caps) do
    if k > 1 then keys[#keys + 1] = ui.text("+", { size = 11, color = style.on_variant }) end
    keys[#keys + 1] = keycap(c)
  end
  return Row {
    id = "bind:" .. b.combo, height = 36, gap = 12, align = "center", padding = { 0, 4 },
    ui.text(b.text, { size = 13, grow = 1, wrap = true, max_lines = 1 }),
    Row(keys),
  }
end

local width = 860
local function sheet()
  local q = query.value:lower()
  local by_group = {}
  for _, b in ipairs(bindings()) do
    local hay = (b.text .. " " .. table.concat(b.caps, " ") .. " " .. b.combo):lower()
    if q == "" or hay:find(q, 1, true) then
      by_group[b.group] = by_group[b.group] or {}
      table.insert(by_group[b.group], b)
    end
  end
  -- Two columns, the groups dealt to the shorter.
  local columns, heights = { {}, {} }, { 0, 0 }
  for _, g in ipairs(groups) do
    local list = by_group[g[1]]
    if list then
      local rows = { gap = 0, align = "stretch" }
      for i, b in ipairs(list) do rows[#rows + 1] = line(b, i) end
      local card = Column {
        id = "group:" .. g[1], gap = 6, align = "stretch", padding = 14, radius = style.round(22),
        background = style.container,
        Row { gap = 8, align = "center", Icon { g[3], size = 18, fill = 1, color = style.primary },
              ui.text(g[2], { size = 13, weight = "semibold", color = style.primary }) },
        Column(rows),
      }
      local c = heights[1] <= heights[2] and 1 or 2
      table.insert(columns[c], card)
      heights[c] = heights[c] + #list + 2
    end
  end
  if heights[1] + heights[2] == 0 then
    return ui.empty { icon = "search_off", title = "No such binding", text = "Try a key's name, or what it does" }
  end
  local half = (width - 24 - 12 - 12) / 2
  return Row {
    gap = 12, align = "start", padding = { 0, 12, 0, 0 },
    Column { width = half, gap = 12, align = "stretch", columns[1] },
    Column { width = half, gap = 12, align = "stretch", columns[2] },
  }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = -1,
  output = "focused",
  keyboard = "exclusive",
  namespace = "callia-cheatsheet",
  visible = function() return open.value end,
  on_key = function(key)
    if key == "Escape" then
      if query.value ~= "" then query.value = "" else open.value = false end
      return true
    end
    return false
  end,

  ui.scrim(),

  Column {
    self = "stretch", align = "center", justify = "center", padding = 40,
    on_click = function() open.value = false end, cursor = "default",
    Column {
      id = "card", on_click = function() end, cursor = "default",
      width = width, max_height = 760, padding = 12, gap = 12, radius = style.round(28),
      background = style.panel, shadow = style.shadow_high, clip = true,
      enter = modal.enter, exit = modal.exit, animate = modal.animate,
      Row {
        gap = 12, padding = { 6, 6, 0, 10 }, align = "center",
        Icon { "keyboard", size = 24, fill = 1, color = style.primary },
        ui.text("Key bindings", { size = 22, weight = "bold", grow = 1 }),
        ui.search { id = "cheatsheet-search", width = 280, height = 40, value = query.value, focus = true,
                    placeholder = "Find a binding", on_change = function(t) query.value = t end },
      },
      Scroll { id = "cheatsheet-scroll", max_height = 640, fade = style.edge_fade,
               function() return sheet() end },
    },
  },
}
