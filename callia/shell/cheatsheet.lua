-- The key bindings, as a sheet: livia.conf's [keys], read as it's saved,
-- each said in words and grouped (apps and the shell, windows, moving
-- around, arranging, workspaces, the hardware keys), the keys as caps.
-- Super + / (livia.conf) or `callia msg cheatsheet toggle`; type to find
-- one, Escape to close.

local ui = require "ui"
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

-- What a spawned command does, for the ones the desktop ships.
local commands = {
  { "^callia msg launcher", "The launcher" }, { "^callia msg wallpapers", "Wallpapers" },
  { "^callia msg desktop edit", "Edit the desktop" }, { "^callia msg clipboard", "What was copied" },
  { "^callia msg switcher next", "Switch windows" }, { "^callia msg switcher previous", "Switch windows, backwards" },
  { "^callia msg cheatsheet", "This sheet" }, { "^callia msg dashboard", "The dashboard" },
  { "^deal", "A terminal" }, { "^files", "Files" }, { "^shot %-r", "A screenshot of a part" },
  { "^shot", "A screenshot" }, { "set%-volume.*%+$", "Volume up" }, { "set%-volume.*%-$", "Volume down" },
  { "set%-mute @DEFAULT_AUDIO_SINK@", "Mute" }, { "set%-mute @DEFAULT_AUDIO_SOURCE@", "Mute the microphone" },
  { "playerctl play%-pause", "Play or pause" }, { "playerctl next", "Next track" },
  { "playerctl previous", "Previous track" },
}

local actions = {
  close = "Close the window", quit = "Leave the session", fullscreen = "Full screen", maximize = "Maximize",
  minimize = "Minimize", restore = "Bring back the last minimized", ["always-on-top"] = "Always on top",
  sticky = "On every workspace", ["toggle-mode"] = "Floating or tiling, the whole desktop",
  ["toggle-floating"] = "Float the window over the tiles", ["toggle-split"] = "Split side by side or stacked",
  ["toggle-gaps"] = "Gaps on or off",
}

local function describe(action)
  local verb, rest = action:match("^(%S+)%s*(.*)$")
  if verb == "spawn" then
    for _, c in ipairs(commands) do if rest:find(c[1]) then return c[2], "apps" end end
    return rest, "apps"
  end
  if actions[verb] then
    local group = (verb == "toggle-mode" or verb == "toggle-floating" or verb == "toggle-split" or verb == "toggle-gaps")
      and "arranging" or "windows"
    return actions[verb], group
  end
  if verb == "focus" then return "Focus the window " .. rest, "moving" end
  if verb == "swap" then return "Trade places, " .. rest, "moving" end
  if verb == "snap" then
    return rest == "up" and "Maximize" or rest == "down" and "Put it back" or ("Snap to the " .. rest .. " half"), "moving"
  end
  if verb == "view" then return "Workspace " .. rest, "workspaces" end
  if verb == "tag" then return "Send the window to workspace " .. rest, "workspaces" end
  if verb == "gaps" then return rest:sub(1, 1) == "-" and "Narrower gaps" or "Wider gaps", "arranging" end
  if verb == "brightness" then return rest:sub(1, 1) == "-" and "Dimmer" or "Brighter", "hardware" end
  return action, "windows"
end

local key_names = {
  ["return"] = "Enter", space = "Space", minus = "−", equal = "=", slash = "/", tab = "Tab", escape = "Esc",
  left = "←", right = "→", up = "↑", down = "↓", print = "Print", backspace = "⌫", delete = "Del",
  xf86audioraisevolume = "Volume +", xf86audiolowervolume = "Volume −", xf86audiomute = "Mute",
  xf86audiomicmute = "Mic mute", xf86monbrightnessup = "Brightness +", xf86monbrightnessdown = "Brightness −",
  xf86audioplay = "Play", xf86audionext = "Next", xf86audioprev = "Previous",
}
local modifier_names = { mod = "Super", super = "Super", alt = "Alt", ctrl = "Ctrl", shift = "Shift" }

local function caps(combo)
  local list = {}
  for part in combo:gmatch("[^+]+") do
    local p = part:lower()
    list[#list + 1] = modifier_names[p] or key_names[p] or (#p == 1 and p:upper()) or p
  end
  return list
end

-- The bindings from the file, in its order, each { caps, text, group };
-- a run of view 1..9 (or tag 1..9) folds into one line.
local function bindings()
  local text = file.value or ""
  local list, in_keys = {}, false
  for line in text:gmatch("[^\n]*") do
    local section = line:match("^%s*%[(.-)%]")
    if section then in_keys = section == "keys"
    elseif in_keys then
      local combo, action = line:match("^%s*([^#=%s][^=]-)%s*=%s*(.-)%s*$")
      if combo and action ~= "" then
        local what, group = describe(action)
        if combo:lower():match("^xf86") then group = "hardware" end -- The keys on the keyboard's top row.
        local digit = combo:match("%+(%d)$")
        local verb = action:match("^(%S+)")
        local last = list[#list]
        if digit and (verb == "view" or verb == "tag") and last and last.fold == verb .. combo:gsub("%d$", "") then
          last.to = digit
        else
          list[#list + 1] = { caps = caps(combo), text = what, group = group, combo = combo,
                              fold = digit and (verb .. combo:gsub("%d$", "")) or nil, from = digit }
        end
      end
    end
  end
  -- A folded run: its last cap reads "1–9", its words without the number.
  for _, b in ipairs(list) do
    if b.to then
      b.caps[#b.caps] = b.from .. "–" .. b.to
      b.text = b.text:gsub("%d+$", "1 to 9")
    end
  end
  return list
end

local groups = {
  { "apps", "Apps and the shell", "apps" }, { "windows", "Windows", "select_window" },
  { "moving", "Moving around", "open_with" }, { "arranging", "Arranging", "dashboard" },
  { "workspaces", "Workspaces", "space_dashboard" }, { "hardware", "Hardware keys", "keyboard" },
}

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
      width = width, max_height = 760, padding = 12, gap = 12, radius = style.round(32),
      background = style.surface, shadow = style.shadow_high, clip = true,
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
