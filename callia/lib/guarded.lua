-- guarded: cal and todo's writes through the calendar service. A write the
-- service refuses because the item's file changed on disk since it was read
-- (a sync, an editor) or went away doesn't fail the app: a toast says so,
-- the item is shown as it is now, and "Write anyway" does it again on that.
-- And the files that can't be read at all: listed, with why, by notice().
--
--   local guarded = require "guarded"
--   guarded.writes(toasts)       -- once, with the app's ui.toasts()
--   guarded.notice()             -- in a sidebar: a widget, or false

local ui = require "ui"

local M = {}

function M.writes(toasts)
  for _, name in ipairs { "save", "delete", "done", "exclude", "split" } do
    local raw = calendar[name]
    rawset(calendar, name, function(...)
      local args = table.pack(...)
      local result = table.pack(pcall(raw, ...))
      if result[1] then return table.unpack(result, 2, result.n) end
      local message = tostring(result[2])
      local gone = message:find("is gone from disk", 1, true)
      if not gone and not message:find("changed on disk", 1, true) then error(message, 0) end
      if gone then
        toasts.show("It was removed elsewhere; nothing was written", { icon = "error" })
      else
        toasts.show("It changed elsewhere, so it's been read again", {
          icon = "sync_problem", action = "Write anyway",
          on_action = function() raw(table.unpack(args, 1, args.n)) end })
      end
      return nil
    end)
  end
end

local open = state(false)

function M.notice()
  local problems = calendar.problems
  if #problems == 0 then return false end
  local rows = {
    Row { id = "problems", gap = 10, align = "center", padding = { 8, 8, 8, 8 }, radius = style.round(12), cursor = "pointer",
          background = callia.alpha(style.danger, 0.12), on_click = function() open.value = not open.value end,
      Icon { "error", size = 18, color = style.danger },
      ui.text(#problems == 1 and "A file can't be read" or #problems .. " files can't be read",
              { size = 13, grow = 1, max_lines = 1 }),
      Icon { open.value and "expand_less" or "expand_more", size = 18, color = style.on_variant } } }
  if open.value then
    for k, p in ipairs(problems) do
      rows[#rows + 1] = Column { id = "problem:" .. k, gap = 2, padding = { 4, 8, 4, 36 },
        ui.text((p.collection and p.collection .. "/" or "") .. (p.path:match("[^/]+$") or p.path),
                { size = 12, weight = "medium", max_lines = 1 }),
        ui.text(p.error, { size = 11, color = style.on_variant, max_lines = 2 }) }
    end
    rows[#rows + 1] = Box { padding = { 2, 8, 4, 36 },
      ui.text("Left as it is on disk; fixed, it shows again.", { size = 11, color = style.on_variant }) }
  end
  return Column { gap = 0, align = "stretch", rows }
end

return M
