-- livia.conf's [keys], read and said in words, for the cheatsheet and
-- Settings' Keys page, so the two can't disagree: local keys = require "keys".
--
--   keys.list(text)        { { combo, action, text, group }, ... } in the file's order
--   keys.folded(text)      the same, with a run of view 1..9 (or tag 1..9) as one line
--   keys.describe(action)  its words and its group
--   keys.caps(combo)       { "Super", "Shift", "Q" }
--   keys.same(a, b)        whether two combos are one binding (mod is super)
--   keys.groups            { { id, title, icon }, ... } in the order shown
--   keys.verbs             what an action can be, for an editor

local conf = require "conf"

local keys = {}

-- What a spawned command does, for the ones the desktop ships.
local commands = {
  { "^callia msg launcher", "The launcher" }, { "^callia msg wallpapers", "Wallpapers" },
  { "^callia msg desktop edit", "Edit the desktop" }, { "^callia msg clipboard", "What was copied" },
  { "^callia msg switcher next", "Switch windows" }, { "^callia msg switcher previous", "Switch windows, backwards" },
  { "^callia msg cheatsheet", "The key bindings" }, { "^callia msg dashboard", "The dashboard" },
  { "^callia msg todo add", "A new task" },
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
  ["toggle-gaps"] = "Gaps on or off", overview = "Every window, zoomed out",
}

function keys.describe(action)
  local verb, rest = action:match("^(%S+)%s*(.*)$")
  verb = verb or action
  if verb == "spawn" then
    for _, c in ipairs(commands) do if rest:find(c[1]) then return c[2], "apps" end end
    return rest, "apps"
  end
  if actions[verb] then
    local group = (verb == "toggle-mode" or verb == "toggle-floating" or verb == "toggle-split" or verb == "toggle-gaps")
      and "arranging" or verb == "overview" and "moving" or "windows"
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
  comma = ",", period = ".", semicolon = ";", apostrophe = "'", grave = "`", backslash = "\\",
  bracketleft = "[", bracketright = "]", home = "Home", ["end"] = "End", prior = "Page Up", next = "Page Down",
  xf86audioraisevolume = "Volume +", xf86audiolowervolume = "Volume −", xf86audiomute = "Mute",
  xf86audiomicmute = "Mic mute", xf86monbrightnessup = "Brightness +", xf86monbrightnessdown = "Brightness −",
  xf86audioplay = "Play", xf86audionext = "Next", xf86audioprev = "Previous",
}
local modifier_names = { mod = "Super", super = "Super", alt = "Alt", ctrl = "Ctrl", shift = "Shift" }
keys.modifiers = { "mod", "ctrl", "alt", "shift" }

function keys.cap(name)
  local p = name:lower()
  return modifier_names[p] or key_names[p] or (#p == 1 and p:upper()) or (p:match("^f%d+$") and p:upper()) or p
end

function keys.caps(combo)
  local list = {}
  for part in combo:gmatch("[^+]+") do list[#list + 1] = keys.cap(part) end
  return list
end

-- A combo split into its modifiers (a set) and its key, lower case; super
-- is mod's.
function keys.parse(combo)
  local mods, key = {}, nil
  local parts = {}
  for part in combo:lower():gmatch("[^+%s]+") do parts[#parts + 1] = part end
  for i, part in ipairs(parts) do
    if i < #parts and modifier_names[part] then mods[part == "super" and "mod" or part] = true
    else key = part end
  end
  -- "super" alone is the key Super, not a modifier.
  return mods, key
end

-- The combo written the way the shipped file writes them: mod, ctrl, alt,
-- shift, then the key.
function keys.combo(mods, key)
  local parts = {}
  for _, m in ipairs(keys.modifiers) do if mods[m] then parts[#parts + 1] = m end end
  parts[#parts + 1] = key
  return table.concat(parts, "+")
end

function keys.same(a, b)
  local ma, ka = keys.parse(a)
  local mb, kb = keys.parse(b)
  return ka ~= nil and ka == kb and keys.combo(ma, ka) == keys.combo(mb, kb)
end

function keys.list(text)
  local list = {}
  for _, entry in ipairs(conf.entries(text, "keys")) do
    local combo, action = entry[1], entry[2]
    if action ~= "" then
      local what, group = keys.describe(action)
      if combo:lower():match("^xf86") then group = "hardware" end -- The keys on the keyboard's top row.
      list[#list + 1] = { combo = combo, action = action, text = what, group = group, caps = keys.caps(combo) }
    end
  end
  return list
end

function keys.folded(text)
  local list = {}
  for _, b in ipairs(keys.list(text)) do
    local digit = b.combo:match("%+(%d)$")
    local verb = b.action:match("^(%S+)")
    local last = list[#list]
    local fold = digit and (verb == "view" or verb == "tag") and (verb .. b.combo:gsub("%d$", "")) or nil
    if fold and last and last.fold == fold then
      last.to = digit
    else
      b.fold, b.from = fold, digit
      list[#list + 1] = b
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

keys.groups = {
  { "apps", "Apps and the shell", "apps" }, { "windows", "Windows", "select_window" },
  { "moving", "Moving around", "open_with" }, { "arranging", "Arranging", "dashboard" },
  { "workspaces", "Workspaces", "space_dashboard" }, { "hardware", "Hardware keys", "keyboard" },
}

-- What a binding can do, for an editor: { verb, words, argument }, where
-- argument is nil (none), "command", "direction", "workspace", "step" or
-- "lr" (left or right; snap takes up and down too).
keys.verbs = {
  { "spawn", "Run a command", "command" },
  { "close", "Close the window" }, { "fullscreen", "Full screen" }, { "maximize", "Maximize" },
  { "minimize", "Minimize" }, { "restore", "Bring back the last minimized" },
  { "always-on-top", "Always on top" }, { "sticky", "On every workspace" },
  { "focus", "Focus the window beside", "direction" }, { "swap", "Trade places with the window beside", "direction" },
  { "snap", "Snap", "direction" }, { "overview", "The overview" },
  { "view", "Show a workspace", "workspace" }, { "tag", "Send the window to a workspace", "workspace" },
  { "toggle-mode", "Floating or tiling, the whole desktop" }, { "toggle-floating", "Float the window over the tiles" },
  { "toggle-split", "Split side by side or stacked" }, { "toggle-gaps", "Gaps on or off" },
  { "gaps", "Gaps wider or narrower", "step" }, { "brightness", "Brightness up or down", "step" },
  { "quit", "Leave the session" },
}

return keys
