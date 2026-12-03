-- The bar, as a caliv component. Save this file and caliv redraws it.
--
-- caliv 0.1 draws what this returns once, when it loads: the clock shows
-- the time the file was last saved. Live values (the clock ticking,
-- workspaces, volume) come with bindings in 0.2 and the compositor service
-- in 0.3.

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
    pill {
      gap = 6,
      Icon { "\u{f17c}", color = theme.highlight },
      Text { _VERSION },
    },

    Spacer {},

    pill {
      gradient = { theme.selection_background, caliv.alpha(theme.accent, 0.5), angle = 0 },
      Text { os.date("%a %d %b  %H:%M") },
    },

    Spacer {},

    pill {
      gap = 6,
      Icon { "\u{f028}", color = theme.accent },
      Text { "Vol" },
    },
    pill {
      background = "#00000000",
      border = 1,
      border_color = theme.muted,
      Text { "0.1", color = theme.muted },
    },
  },
}
