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

---A pill whose corners tighten as it's pressed: { "Save", kind = "filled", icon, on_click }.
---@param t { [1]: string, kind?: "filled"|"tonal"|"outlined"|"text"|"danger", size?: "small"|"medium"|"large", icon?: string, fill?: number, on_click?: fun(button: callia.Button), id?: string|number, grow?: number, self?: callia.Align, height?: number }
---@return callia.Widget
function ui.button(t) end

---An icon button; with selected a toggle, round when off and a filled rounded square when on.
---@param t { [1]: string, kind?: "standard"|"filled"|"tonal"|"outlined"|"danger", on_click?: fun(button: callia.Button), selected?: boolean, fill?: boolean, id?: string|number, size?: number, width?: number, grow?: number }
---@return callia.Widget
function ui.icon_button(t) end

---The floating action button; unfolds its label on hover, or always when extended.
---@param t { [1]: string, label?: string, extended?: boolean, on_click?: fun(button: callia.Button), id?: string|number, size?: number }
---@return callia.Widget
function ui.fab(t) end

---A chip: filter (selected fills it with a check, off is dashed), assist, or input (on_remove adds its ×).
---@param t { [1]: string, kind?: "filter"|"assist"|"input", selected?: boolean, icon?: string, count?: number, on_click?: fun(button: callia.Button), on_remove?: fun(), id?: string|number, height?: number }
---@return callia.Widget
function ui.chip(t) end

---@param t { on: boolean, on_change: fun(new: boolean), icon?: string, id?: string|number }
---@return callia.Widget
function ui.switch(t) end

---@param t { checked: boolean, on_change: fun(new: boolean), id?: string|number }
---@return callia.Widget
function ui.checkbox(t) end

---@param t { selected: boolean, on_change: fun(selected: true), id?: string|number }
---@return callia.Widget
function ui.radio(t) end

---value from 0 to 1, dragged, scrolled or Left and Right; size "large" is a 40 px track with icon inside.
---@param t { value: number, on_change: fun(value: number), width?: number, step?: number, size?: "medium"|"large", icon?: string, from?: string, to?: string, on_from?: fun(), on_to?: fun(), bubble?: false|fun(value: number): string, track?: number, handle?: number, id?: string|number }
---@return callia.Widget
function ui.slider(t) end

---Wavy progress, a line or a ring; playing = false eases the wave flat.
---@param t { value: number, ring?: boolean, size?: number, width?: number, thickness?: number, wavy?: boolean, playing?: boolean, amplitude?: number, waves?: number, wavelength?: number, speed?: number, id?: string|number }
---@return callia.Widget
function ui.progress(t) end

---Material 3 Expressive's loading indicator. Call at the top of a file; the result makes the widget.
---@param t? { size?: number, contained?: boolean, color?: string, background?: string }
---@return fun(t?: { id?: string, size?: number, contained?: boolean, color?: string, background?: string }): function
function ui.loading(t) end

---A snackbar pill at the bottom of the Box it's the last child of.
---@param t { text?: string, icon?: string, action?: string, on_action?: function, on_close?: function, id?: string, bottom?: number, max_width?: number }
function ui.snackbar(t) end

---One snackbar at a time for a window.
---@return { show: fun(text: string, options?: { icon?: string, action?: string, on_action?: function, seconds?: number }), close: function, view: fun(t?: { id?: string, bottom?: number }): function }
function ui.toasts() end

---A control's colours for kind on the surface being built on.
---@param kind "filled"|"tonal"|"outlined"|"text"|"danger"
---@return { background: callia.Color, hovered: callia.Color, text: callia.Color, border?: callia.Color }
function ui.control_colors(kind) end

---Expressive's connected button group: one choice of several, its pill travelling between them.
---@param t { options: { [1]: any, [2]: string, [3]?: string, icon?: string }[], value: any, on_change: fun(value: any), small?: boolean, id?: string|number }
---@return callia.Widget
function ui.segmented(t) end

---A number between − and + as connected buttons; the number rolls as it changes.
---@param t { value: number, min?: number, max?: number, step?: number, on_change?: fun(value: number), format?: fun(value: number): string, width?: number, small?: boolean, id?: string|number }
---@return callia.Widget
function ui.stepper(t) end

---Expressive's split button: a main action, and a chevron opening a menu of the others.
---@param t { [1]: string, icon?: string, on_click?: fun(), open: callia.State, items?: table[], kind?: string, height?: number, menu_width?: number, id?: string|number }
---@return callia.Widget
function ui.split_button(t) end

---A pill holding a row of buttons, for a page's header.
---@param t { id?: string|number, background?: callia.Color, [integer]: callia.Widget }
---@return callia.Widget
function ui.toolbar(t) end

---How a surface opens and closes: fills the card's enter, exit, animate, origin_x and origin_y.
---@param kind "panel"|"modal"|"transient"
---@param options? { origin?: table|fun(): table?, bottom?: boolean|fun(): boolean, side?: "right"|"left", inset?: number, rise?: number|fun(): number, edge?: string|fun(): string, distance?: number }
---@param props? table
---@return table
function ui.motion(kind, options, props) end

---One surface open at a time: the others close.
---@param name string
function ui.only(name) end

---A group's selection indicator, built in the chosen item; it travels from the one chosen before.
---@param name string
---@param radius number|number[]
---@param color callia.Color
---@return callia.Widget
function ui.indicator(name, radius, color) end

---Numbers that roll: a character to a clipped slot, the changed ones sliding out and in.
---@param t { [1]: string|number, text?: string, id?: string|number, font?: string, size?: number, weight?: number, stretch?: number, round?: number, color?: callia.Color, direction?: 1|-1, self?: string }
---@return callia.Widget
function ui.roll(t) end

---Text that cross-fades when it changes; options are ui.text's, with an id it needs, and raw = true for a plain Text.
---@param text string
---@param options { id: string, raw?: boolean, [string]: any }
---@return callia.Widget
function ui.fade_text(text, options) end

---Where the widget with this id is, in the area the bars leave, as six numbers to send with a message.
---@param id string
---@return number? x, number? y, number? width, number? height, number? right, number? bottom
function ui.from(id) end

---ui.from's numbers read back from a message's words, or nil.
---@return { x: number, y: number, width: number, height: number, right: number, bottom: number }?
function ui.origin(x, y, width, height, right, bottom) end

---A card's enter (or exit, leaving) that grows it out of origin; at is where its corner sits in the area.
---@param origin { x: number, y: number, width: number, height: number, right: number, bottom: number }?
---@param at { right?: number, left?: number, top?: number, bottom?: number }
---@param leaving? boolean
---@return table?
function ui.grow_from(origin, at, leaving) end

---A list row; leading is an icon (in a circle) or a widget; selected gives it a pill.
---@param t { title: string|fun(): string, selected?: boolean, radius?: number, subtitle?: string|fun(): string, subtitle_width?: number, info?: string, leading?: string|callia.Widget, trailing?: callia.Widget, on_click?: fun(button: callia.Button), id?: string|number }
---@return callia.Widget
function ui.row(t) end

---A heading over a card of rows: { "Title", row, row, ... }.
---@param t table
---@return callia.Widget
function ui.section(t) end

---Two of a section's rows side by side, an equal share of the width each.
---@param a callia.Widget|fun(): callia.Widget
---@param b? callia.Widget|fun(): callia.Widget
---@param id? string|number
---@return table
function ui.pair(a, b, id) end

---Material's text field: filled or outlined, a label, supporting text, an error.
---@param t { value?: string|fun(): string, label?: string, placeholder?: string, kind?: "filled"|"outlined", icon?: string, trailing?: callia.Widget, supporting?: string, error?: string|boolean, secret?: boolean, on_submit?: fun(text: string), on_change?: fun(text: string), width?: number, focus?: boolean, id?: string|number }
---@return callia.Widget
function ui.field(t) end

---A pill to search in, with a clear button once there's something.
---@param t { value?: string, placeholder?: string, on_change?: fun(text: string), on_submit?: fun(text: string), leading?: callia.Widget, trailing?: callia.Widget, width?: number, grow?: number, height?: number, background?: callia.Color, focus?: boolean, id?: string|number }
---@return callia.Widget
function ui.search(t) end

---A tooltip around a widget: { "Text", widget }.
---@param t { [1]: string, [2]: callia.Widget, place?: "above"|"below"|"left"|"right", delay?: number, id?: string|number, grow?: number }
---@return callia.Widget
function ui.tooltip(t) end

---@class ui.Tip
---@field on_hover fun(inside: boolean) The widget's on_hover
---@field popup fun(): callia.Widget? Among the widget's children
---@field hide fun() From the widget's on_click

---A tooltip's parts, for a widget of your own.
---@param text string
---@param options? { key?: string, place?: "above"|"below"|"left"|"right", delay?: number }
---@return ui.Tip
function ui.tip(text, options) end

---@class ui.MenuItem
---@field [1] string
---@field icon? string
---@field on_click? fun()
---@field trailing? string A shortcut's text
---@field danger? boolean
---@field selected? boolean
---@field disabled? boolean

---Material's menu, shown while open.value: put it in what opens it.
---@param t { open: callia.State, place?: "below"|"above"|"right"|"left"|"pointer", width?: number, icons?: boolean, offset?: number, id?: string, [integer]: ui.MenuItem|"-" }
---@return fun(): callia.Widget?
function ui.menu(t) end

---The screen dimmed behind a modal panel.
---@param t? { on_click?: fun(), opacity?: number, width?: number, height?: number }
---@return callia.Widget
function ui.scrim(t) end

---A month of days; the arrows or the wheel move the month.
---@param t { value?: { year: integer, month: integer, day: integer }, on_change?: fun(date: { year: integer, month: integer, day: integer }), first_weekday?: 1|7, background?: callia.Color, id?: string }
---@return fun(): callia.Widget
function ui.date_picker(t) end

---The hour and minute in big tiles; twelve adds AM and PM.
---@param t { value?: { hour: integer, minute: integer }, on_change?: fun(time: { hour: integer, minute: integer }), twelve?: boolean, step?: integer, background?: callia.Color, id?: string }
---@return callia.Widget
function ui.time_picker(t) end

---A sidebar's entry: { icon, "Label", selected, on_click }.
---@param t { icon: string, [1]: string, selected?: boolean, group?: string, badge?: string|number, on_click?: fun(button: callia.Button), id?: string|number }
---@return callia.Widget
function ui.nav(t) end

---Shortcuts as an on_key: { ["ctrl+q"] = f, Escape = g }; a function returning false lets the key go on.
---@param map table<string, fun(): boolean?>
---@return fun(key: string, mods: callia.Mods, text: string?): boolean?
function ui.keys(map) end

---Material's cards: filled, elevated or outlined; the children are what's in it.
---@param t { kind?: "filled"|"elevated"|"outlined", on_click?: fun(button: callia.Button), padding?: number|number[], gap?: number, radius?: number, width?: number, height?: number, grow?: number, self?: callia.Align, align?: callia.Align, background?: callia.Color, id?: string|number, [integer]: callia.Widget|false|nil }
---@return callia.Widget
function ui.card(t) end

---A big number in a tile.
---@param t { value: string|number, unit?: string, label: string, icon?: string, progress?: number, wavy?: boolean, kind?: ui.SurfaceKind, size?: number, width?: number, grow?: number, id?: string|number }
---@return callia.Widget
function ui.stat(t) end

---What shows where there's nothing.
---@param t { icon?: string, title: string, text?: string, action?: callia.Widget, shape?: callia.ShapeName, max_width?: number, grow?: number, id?: string|number }
---@return callia.Widget
function ui.empty(t) end

---@alias ui.NavItem { [1]: any, [2]: string, [3]: string, [4]?: string|number }

---Material's navigation rail.
---@param t { items: ui.NavItem[], value: any, on_change?: fun(value: any), top?: callia.Widget, background?: callia.Color, id?: string }
---@return callia.Widget
function ui.rail(t) end

---The rail's items in a row, at a narrow window's foot.
---@param t { items: ui.NavItem[], value: any, on_change?: fun(value: any), background?: callia.Color, id?: string }
---@return callia.Widget
function ui.nav_bar(t) end

---A side panel over a scrim; the children are what's in it.
---@param t { title?: string, side?: "right"|"left", width?: number, on_close?: fun(), id?: string|number, [integer]: callia.Widget|false|nil }
---@return callia.Widget
function ui.sheet(t) end

return ui
