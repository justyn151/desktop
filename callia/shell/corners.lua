-- The screen's other corners, rounded in the bar's colour while the bar is
-- latched and callia.conf's [bar] corners is on, so the desktop looks
-- framed: a strip along the edge across from the bar's, as thin as a
-- corner, taking no input. The bar's own corners are its fillets (bar.lua).

local barlayout = require "barlayout"
local look = barlayout.look()
local on = look.style == "latch" and look.corners and look.background ~= "none"
local across = { top = "bottom", bottom = "top", left = "right", right = "left" }

local function bar_edge() return compositor.mode() == "floating" and look.edge or "top" end
local function edge() return across[bar_edge()] end
local function side() local e = edge() return e == "left" or e == "right" end

return Layer {
  layer = "overlay",
  anchor = edge,
  namespace = "callia-corners",
  visible = on,
  input = false,
  exclusive = -1,
  width = function() return side() and look.fillet or nil end,
  height = function() return not side() and look.fillet or nil end,
  function()
    local at = edge()
    return (side() and Column or Row) {
      self = "stretch",
      style.fillet(at, "start", look.fillet, barlayout.colors(look.theme).fill), Spacer {}, style.fillet(at, "end", look.fillet, barlayout.colors(look.theme).fill),
    }
  end,
}
