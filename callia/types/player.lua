---@meta
-- lib/player.lua: what's playing, as the dashboard's and the island's card.
local player = {}

---Where it's shown: while any is, the timeline samples the sound.
---@param who string
---@param on boolean
function player.showing(who, on) end

---The card: cover, track, the timeline dancing to the sound, the controls. nil when nothing plays.
---@param t? { width?: number, padding?: number, radius?: number, id?: string, enter?: table, exit?: table }
---@return callia.Widget?
function player.card(t) end

---Cover, title and a few bars, for the island's pill.
---@param t? { height?: number, width?: number }
---@return callia.Widget?
function player.compact(t) end

---A few bars dancing to the sound (a binding).
---@param t? { count?: integer, height?: number, colors?: table }
---@return function
function player.bars(t) end

---The cover's scheme, or the theme's: background, ink, muted, accent, on_accent, track.
---@return table<string, callia.Color>
function player.colors() end

return player
