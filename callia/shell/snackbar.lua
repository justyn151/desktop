-- The shell's snackbar: one short message at the foot of the focused
-- screen, with an action, for what the shell did that can be taken back
-- (the history cleared, an app unpinned from the dock). Material 3's
-- snackbar on the inverse surface (ui.snackbar), one at a time, a newer one
-- taking its place; it goes after 4 s, or 6 with an action.
--
-- Other components show one with
--   callia.send("snackbar", "show", from, token, text, icon, action)
-- and when its action is pressed it sends back
--   callia.send(from, "undo", token)
-- The one who asked keeps its own clock for when the undo runs out, so
-- nothing waits on this component. From the command line:
--   callia msg snackbar show "" "" "Hello"

local ui = require "ui"

-- The message showing, kept as one string so it outlasts the file running
-- again (a new palette does that): text, icon, action, from and token, a
-- unit separator between them. Its clock starts again after a run.
local SEP = "\31"
local kept = callia.keep("toast", "")
local timer

local function decode(s)
  if s == "" then return nil end
  local f = {}
  for part in (s .. SEP):gmatch("(.-)" .. SEP) do f[#f + 1] = part end
  return { text = f[1], icon = f[2] ~= "" and f[2] or nil, action = f[3] ~= "" and f[3] or nil,
           from = f[4], token = f[5] }
end

local function close()
  if timer then timer:stop() timer = nil end
  kept.value = ""
end

local function show(s)
  if timer then timer:stop() end
  kept.value = s
  local toast = decode(s)
  timer = callia.after(toast.action and 6 or 4, function()
    timer = nil
    if kept.value == s then kept.value = "" end
  end)
end
if kept.value ~= "" then show(kept.value) end

callia.on_message(function(word, from, token, text, icon, action)
  if word == "hide" then close() return end
  if word ~= "show" then error("snackbar: show or hide, not " .. tostring(word)) end
  if not text or text == "" then error("snackbar: show FROM TOKEN TEXT [ICON] [ACTION]") end
  local fields = { text, icon or "", action or "", from or "", token or "" }
  for i, f in ipairs(fields) do fields[i] = tostring(f):gsub(SEP, " ") end
  show(table.concat(fields, SEP))
end)

local function act()
  local toast = decode(kept.value)
  close()
  if toast and toast.from ~= "" then callia.send(toast.from, "undo", toast.token or "") end
end

return Layer {
  layer = "overlay",
  anchor = "bottom",
  output = "focused",
  width = 620, height = 120, -- Room for the shadow.
  input = "shape",
  namespace = "callia-snackbar",
  visible = function() return kept.value ~= "" end,

  function()
    local toast = decode(kept.value)
    if not toast then return nil end
    return ui.snackbar { id = "snackbar", text = toast.text, icon = toast.icon, action = toast.action,
                         on_action = act, on_close = close, bottom = 28 }
  end,
}
