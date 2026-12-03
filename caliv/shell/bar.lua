-- The bar, as a caliv component. Save this file and caliv redraws it.
--
-- Values that change are bindings: a function where a value goes. caliv
-- calls it when it builds the bar, and builds again when anything it read
-- changes: the clock, a state, a command's output, the theme. Workspaces
-- and the focused window come with the compositor service in 0.3.

-- The volume, from vol: a line such as "Volume: 0.30 [MUTED]" on every
-- change. nil until it prints, and while vol isn't there.
local volume = exec.watch("vol --follow")

local function level()
  local v = volume.value and volume.value:match("Volume: ([%d.]+)")
  return v and math.floor(tonumber(v) * 100 + 0.5)
end

local function muted()
  return volume.value ~= nil and volume.value:find("MUTED") ~= nil
end

local pill = function(children)
  children.padding = children.padding or { 0, 10 }
  children.height = children.height or 20
  children.radius = 10
  children.background = children.background or theme.selection_background
  return Row(children)
end

return Layer {
  anchor = "top",
  height = 28,
  exclusive = true,
  background = caliv.alpha(theme.background, 0.9),
  padding = { 0, 6 },

  Row {
    gap = 6,

    pill {
      background = theme.accent,
      Text { "caliv", bold = true, color = theme.background },
    },

    Spacer {},

    -- The clock: built again when the minute turns.
    pill {
      gap = 8,
      gradient = { theme.selection_background, caliv.alpha(theme.accent, 0.5), angle = 0 },
      Text { function() return clock.format("%a %d %b  %H:%M") end },
    },

    Spacer {},

    -- The volume: the pill's width springs as the number changes, and it
    -- turns urgent when muted.
    function()
      local n = level()
      if not n then
        return nil
      end
      return pill {
        id = "volume",
        gap = 6,
        background = muted() and caliv.alpha(theme.urgent, 0.35) or theme.selection_background,
        animate = { width = spring {}, background = ease { duration = 0.2 } },
        enter = { opacity = 0, translate_y = -8 },
        Icon { muted() and "\u{f0581}" or "\u{f057e}", color = muted() and theme.urgent or theme.foreground },
        Text { n .. "%" },
        -- A level meter that grows with the volume.
        Box {
          width = 40, height = 4, radius = 2, align = "start",
          background = caliv.alpha(theme.foreground, 0.2),
          Box {
            id = "meter",
            width = math.min(n, 100) * 0.4, height = 4, radius = 2,
            background = muted() and theme.urgent or theme.foreground,
            animate = { width = spring { stiffness = 260, damping = 24 } },
          },
        },
      }
    end,

    pill {
      background = "#00000000",
      border = 1,
      border_color = theme.muted,
      Text { caliv.version, color = theme.muted },
    },
  },
}
