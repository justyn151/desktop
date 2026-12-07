---@meta ui
-- callia's shipped `ui` module (lib/ui.lua), for lua-language-server.
-- Written by callia on every start: edits here are lost.

---@class ui
local ui = {}

---@alias ui.SurfaceKind "surface"|"container_lowest"|"container_low"|"container"|"container_high"|"primary"|"primary_container"|"secondary"|"secondary_container"|"tertiary"|"tertiary_container"|"danger"|"danger_container"|"inverse"

---@class ui.Colors
---@field kind ui.SurfaceKind
---@field background callia.Color
---@field content callia.Color What's written on it
---@field variant callia.Color Quieter writing
---@field outline callia.Color
---@field hover callia.Color
---@field press callia.Color
---@field nested ui.SurfaceKind The surface a card on it takes

---Build what's on a surface of this kind: widgets made inside take their colours from it.
---@generic T
---@param kind ui.SurfaceKind
---@param build fun(): T
---@return T
function ui.surface(kind, build) end

---The colours of a kind of surface, or of the one being built on.
---@param kind? ui.SurfaceKind
---@return ui.Colors
function ui.colors(kind) end

---The kind of surface being built on.
---@return ui.SurfaceKind
function ui.on() end

---A Material Symbol in the surface's content colour.
---@param name string
---@param options? callia.Props
---@return callia.Widget
function ui.icon(name, options) end

---A label in style.font, in the surface's content colour; other options are Text's properties.
---@param text string|fun(): string
---@param options? callia.Props|{ weight?: string }
---@return callia.Widget
function ui.text(text, options) end

---A pill: { "Save", kind = "filled", icon, on_click }.
---@param t { [1]: string, kind?: "filled"|"tonal"|"danger"|"text", icon?: string, on_click?: fun(button: callia.Button), id?: string|number, grow?: number, self?: callia.Align, height?: number }
---@return callia.Widget
function ui.button(t) end

---A round button with an icon, filled when selected.
---@param t { icon: string, on_click?: fun(button: callia.Button), selected?: boolean, id?: string|number, size?: number }
---@return callia.Widget
function ui.icon_button(t) end

---@param t { on: boolean, on_change: fun(new: boolean), id?: string|number }
---@return callia.Widget
function ui.switch(t) end

---value from 0 to 1, dragged or scrolled.
---@param t { value: number, on_change: fun(value: number), width?: number, step?: number, id?: string|number }
---@return callia.Widget
function ui.slider(t) end

---@param t { options: { [1]: any, [2]: string }[], value: any, on_change: fun(value: any), id?: string|number }
---@return callia.Widget
function ui.segmented(t) end

---A list row; leading is an icon or a widget.
---@param t { title: string|fun(): string, subtitle?: string|fun(): string, subtitle_width?: number, leading?: string|callia.Widget, trailing?: callia.Widget, on_click?: fun(button: callia.Button), id?: string|number }
---@return callia.Widget
function ui.row(t) end

---A heading over a card of rows: { "Title", row, row, ... }.
---@param t table
---@return callia.Widget
function ui.section(t) end

---A one-line text field; on_submit(text) on Enter.
---@param t { value?: string|fun(): string, placeholder?: string, on_submit?: fun(text: string), on_change?: fun(text: string), width?: number, focus?: boolean, id?: string|number }
---@return callia.Widget
function ui.field(t) end

---A sidebar's entry: { icon, "Label", selected, on_click }.
---@param t { icon: string, [1]: string, selected?: boolean, on_click?: fun(button: callia.Button), id?: string|number }
---@return callia.Widget
function ui.nav(t) end

---Shortcuts as an on_key: { ["ctrl+q"] = f, Escape = g }; a function returning false lets the key go on.
---@param map table<string, fun(): boolean?>
---@return fun(key: string, mods: callia.Mods, text: string?): boolean?
function ui.keys(map) end

return ui
