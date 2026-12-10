-- The clipboard's history: Super+V (`callia msg clipboard toggle`) opens
-- what clip kept, newest first. Type to filter, Enter puts the selected one
-- back on the clipboard (Ctrl+V then pastes it), Shift+Delete removes it,
-- Escape or a click outside closes.
--
--   Up, Down, Ctrl+P, Ctrl+N   move the selection
--   Ctrl+U                     clear the search
--
-- clip is the daemon that keeps copies alive after their app quits and
-- stores the history; this keeps it running (`clip follow` starts it when
-- none runs) from the moment callia starts.

local ui = require "ui"
local modal = ui.motion("modal", { rise = -14 }) -- How it opens and closes: dropping in from the top.

local rows = 7
local row_height = 60

local clearing = state(false) -- "Clear all" asking.
local open = state(false)
callia.on_change(function() return open.value end, function(on) if on then ui.only("clipboard") end end) -- One open at a time.
local query = state("")
local selected = state(1)
local entries = state({})       -- { id, age, kind, preview }
local message = state(nil)      -- Why the last command failed.

-- "changed N" at every change of the history, and once when it starts.
local follow = exec.watch("clip follow")

local last_newest -- The newest entry's id at the last read.
local function refresh()
  exec.run("clip list", function(output, status)
    if status ~= 0 then
      entries.value = {}
      message.value = output:match("clip: ([^\n]*)") or "clip isn't running"
      return
    end
    local list = {}
    for line in output:gmatch("[^\n]+") do
      local id, age, kind, preview = line:match("^(%d+)\t([^\t]*)\t([^\t]*)\t(.*)$")
      if id then list[#list + 1] = { id = tonumber(id), age = age, kind = kind, preview = preview } end
    end
    -- Something new copied (not the first read, nor one removed): the
    -- island says so.
    local newest = list[1]
    if newest and last_newest and newest.id > last_newest then
      callia.send("island", "copied", newest.kind, newest.preview)
    end
    if newest then last_newest = newest.id end
    entries.value = list
    message.value = nil
  end)
end
callia.on_change(function() return follow.value end, refresh)

-- What the search keeps: every word typed is in the preview, case aside.
local function matches()
  local words = {}
  for word in query.value:lower():gmatch("%S+") do words[#words + 1] = word end
  local list = {}
  for _, entry in ipairs(entries.value) do
    local text = entry.preview:lower()
    local all = true
    for _, word in ipairs(words) do
      if not text:find(word, 1, true) then all = false break end
    end
    if all then list[#list + 1] = entry end
  end
  return list
end

local function close() open.value = false end

local function show()
  query.value, selected.value, message.value = "", 1, nil
  refresh()
  open.value = true
end

callia.on_message(function(what)
  if what == "toggle" then
    if open.value then close() else show() end
  elseif what == "show" then show()
  elseif what == "hide" then close()
  end
end)

local function pick(entry)
  if not entry then return end
  exec.run("clip copy " .. entry.id, function(output, status)
    if status == 0 then close() else message.value = output:match("clip: ([^\n]*)") or "couldn't copy it" end
  end)
end

local function remove(entry)
  if not entry then return end
  -- clip says it changed, and the list is read again.
  exec.run("clip delete " .. entry.id)
end

local function move(by)
  local count = #matches()
  if count == 0 then return end
  selected.value = math.max(1, math.min(count, selected.value + by))
end

local function on_key(key, mods)
  local ctrl = mods.ctrl
  if key == "Escape" then close()
  elseif key == "Return" then pick(matches()[selected.value])
  elseif key == "Delete" and mods.shift then remove(matches()[selected.value])
  elseif key == "Down" or (ctrl and (key == "n" or key == "j")) then move(1)
  elseif key == "Up" or (ctrl and key == "p") then move(-1)
  elseif key == "Page_Down" then move(rows)
  elseif key == "Page_Up" then move(-rows)
  elseif ctrl and key == "u" then query.value = ""
  else return false
  end
  return true
end

local kind_icons = { text = "notes", image = "image", files = "folder", html = "code" }

local function row(entry, index)
  local chosen = index == selected.value
  local multi = entry.preview:find(" \u{23ce} ", 1, true)
  local title = multi and entry.preview:sub(1, multi - 1) or entry.preview
  local lines = multi and entry.preview:sub(multi + #" \u{23ce} ")
  local reveal = ui.reveal("e" .. entry.id)
  -- The secondary container is one indicator that travels from entry to
  -- entry as the selection moves (ui.indicator).
  return Box {
    id = "e" .. entry.id, height = row_height, self = "stretch",
    radius = style.round(18), cursor = "pointer",
    background = style.clear,
    hovered = not chosen and { background = style.hover(style.surface, style.on_surface) } or nil,
    pressed = style.squeeze(18, 0.98),
    enter = style.stagger_from,
    animate = style.stagger(index, { background = style.soft, radius = style.quick, scale = style.quick }),
    on_click = function() pick(entry) end,
    on_hover = reveal.on_hover,
    chosen and ui.indicator("clipboard:indicator", style.round(18), style.secondary_container) or nil,
    Row {
    id = "e" .. entry.id .. ":content", self = "stretch", padding = { 0, 12, 0, 10 }, gap = 14, align = "center",
    Box {
      width = 40, height = 40, radius = style.round(20), justify = "center", align = "center",
      background = chosen and style.primary or style.container_high,
      animate = { background = style.soft },
      Icon { kind_icons[entry.kind] or "content_paste", size = 20, fill = chosen and 1 or 0,
             color = chosen and style.on_primary or style.on_variant },
    },
    Column {
      grow = 1, gap = 2,
      ui.text(title ~= "" and title or "(blank)", { size = 14, weight = "medium", max_lines = 1, wrap = true,
                                                    color = chosen and style.on_secondary_container or style.on_surface }),
      ui.text((lines and (lines .. " · ") or "") .. entry.age .. " ago",
              { size = 12, color = chosen and style.on_secondary_container or style.on_variant }),
    },
    -- Delete on the row under the pointer, or the one chosen by keys.
    reveal.wrap(ui.icon_button { "delete", id = "e" .. entry.id .. ":delete", size = 32,
                                 on_click = function() remove(entry) end }, chosen),
    },
  }
end

local function results()
  local list = matches()
  if #list == 0 then
    return ui.empty {
      id = "empty", icon = query.value == "" and "content_paste_off" or "search_off",
      title = message.value or (query.value == "" and "Nothing copied yet" or "No matches"),
      text = query.value == "" and not message.value and "What you copy shows up here, newest first" or nil,
    }
  end
  if selected.value > #list then selected.value = #list end
  local items = {}
  for i, entry in ipairs(list) do items[i] = row(entry, i) end
  local chosen = list[selected.value]
  return Scroll {
    id = "results", fade = style.edge_fade,
    max_height = rows * row_height + (rows - 1) * 2,
    follow = chosen and ("e" .. chosen.id) or nil,
    List { gap = 2, padding = #list > rows and { 0, 12, 0, 0 } or 0, items },
  }
end

local function key_cap(label)
  return Box {
    height = 20, padding = { 0, 6 }, radius = style.round(6), background = style.container_high,
    ui.text(label, { size = 11, weight = "semibold", color = style.on_variant }),
  }
end

local function footer()
  local count = #entries.value
  return Row {
    id = "footer", height = 28, padding = { 0, 8 }, gap = 6, align = "center",
    message.value and ui.text(message.value, { size = 12, color = style.danger })
      or ui.text(count == 1 and "1 copy" or (count .. " copies"), { size = 12, color = style.on_variant }),
    Spacer {},
    key_cap("\u{21b5}"), ui.text("copy", { size = 11, color = style.on_variant }),
    Box { width = 6 },
    key_cap("\u{21e7}del"), ui.text("remove", { size = 11, color = style.on_variant }),
    Box { width = 6 },
    key_cap("esc"), ui.text("close", { size = 11, color = style.on_variant }),
  }
end

return Layer {
  layer = "overlay",
  anchor = "fill",
  exclusive = -1,
  output = "focused",
  keyboard = "exclusive",
  namespace = "callia-clipboard",
  visible = function() return open.value end,
  on_key = on_key,

  ui.scrim(),

  -- Over the scrim, so a click anywhere but the card closes.
  Column {
    self = "stretch", align = "center", padding = { 120, 0, 0, 0 },
    on_click = close, cursor = "default",
    Column {
      id = "card",
      on_click = function() end,
      cursor = "default",
      width = 600, padding = 12, gap = 8, radius = style.round(28),
      background = style.panel, shadow = style.shadow_high,
      clip = true, origin_y = 0,
      enter = modal.enter, exit = modal.exit, animate = modal.animate,
      Row { gap = 10, padding = { 4, 6, 0, 6 }, align = "center",
        Icon { "content_paste", size = 22, fill = 1, color = style.primary },
        ui.text("Clipboard", { size = 18, weight = "semibold", grow = 1 }),
        function()
          if #entries.value == 0 then return nil end
          -- Asks once: the first click turns it into the question.
          local asking = clearing.value
          return ui.button { asking and "Clear them all?" or "Clear all", kind = asking and "danger" or "text",
                             icon = "delete_sweep", id = "clear",
                             on_click = function()
                               if not asking then
                                 clearing.value = true
                                 callia.after(4, function() clearing.value = false end)
                                 return
                               end
                               clearing.value = false
                               exec.run("clip clear")
                             end }
        end },
      function()
        return ui.search {
          id = "query", grow = 1, focus = true, placeholder = "Search what was copied",
          value = query.value,
          on_change = function(text) query.value, selected.value = text, 1 end,
        }
      end,
      results,
      footer,
    },
  },
}
