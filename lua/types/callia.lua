---@meta
-- callia's components and apps, for lua-language-server. callia writes this
-- file into ~/.config/callia/.types/ on every start: edits here are lost.
-- The reference it follows is callia's README, "Writing components".

---@alias callia.Color string "#rgb", "#rrggbb" or "#rrggbbaa"
---@alias callia.Button "left"|"right"|"middle"|"back"|"forward"
---@alias callia.Align "start"|"center"|"end"|"stretch"
---@alias callia.Justify "start"|"center"|"end"|"between"
---@alias callia.Cursor "default"|"pointer"|"text"|"grab"|"not-allowed"
---@alias callia.Padding number|number[] A number, { vertical, horizontal }, { top, horizontal, bottom } or { top, right, bottom, left }
---@alias callia.Motion callia.Spring|callia.Ease|boolean
---@alias callia.Widget table A widget, as Box { ... } returns it
---@alias callia.Child callia.Widget|false|nil|fun(): (callia.Widget|callia.Widget[]|nil)

---@alias callia.ShapeName "rect"|"circle"|"pill"|"square"|"diamond"|"triangle"|"pentagon"|"hexagon"|"cookie4"|"cookie6"|"cookie7"|"cookie9"|"cookie12"|"clover4"|"clover8"|"flower"|"sunny"|"very_sunny"|"burst"|"soft_burst"

---@param t callia.Props
---@return callia.Widget
function Wave(t) end

---@class callia.Spring
---@class callia.Ease

---@class callia.Shadow
---@field x? number
---@field y? number 2 by default
---@field blur? number 8 by default
---@field spread? number
---@field color? callia.Color "#00000059" by default

---@class callia.Mods
---@field shift boolean
---@field ctrl boolean
---@field alt boolean
---@field super boolean

---@class callia.Looks What `animate` takes: for `hovered`, `pressed`, `enter` and `exit`
---@field width? number
---@field height? number
---@field opacity? number
---@field translate_x? number
---@field translate_y? number
---@field scale? number
---@field rotation? number
---@field radius? number|number[]
---@field shape? callia.ShapeName
---@field border? number
---@field background? callia.Color
---@field color? callia.Color
---@field border_color? callia.Color
---@field ring? number
---@field ring_color? callia.Color
---@field ring_gap? number
---@field reveal? number
---@field progress? number
---@field amplitude? number
---@field weight? number
---@field stretch? number
---@field round? number
---@field fill? number

---Any property may also be a binding: a function returning its value, run again when what it read changes.
---@class callia.Props
---@field [integer] callia.Child|string Children in order; a Text's or Icon's first entry is its text, an Image's its path
---@field width? number|fun(): number Logical pixels; from the content when left out
---@field height? number|fun(): number
---@field min_width? number|fun(): number
---@field min_height? number|fun(): number
---@field max_width? number|fun(): number
---@field max_height? number|fun(): number
---@field grow? number|fun(): number Share of the free space along the parent row or column
---@field padding? callia.Padding|fun(): callia.Padding
---@field gap? number|fun(): number Space between a row's or column's children
---@field align? callia.Align|fun(): callia.Align Children across the main axis (a box: both)
---@field justify? callia.Justify|fun(): callia.Justify Children along the main axis when nothing grows
---@field self? callia.Align|fun(): callia.Align This widget's own align, overriding the parent's
---@field background? callia.Color|fun(): callia.Color
---@field gradient? table|fun(): table { "#from", "#to", angle = 90 }, in place of background
---@field radius? number|number[]|fun(): (number|number[]) A number, or { top-left, top-right, bottom-right, bottom-left }
---@field shape? callia.ShapeName|fun(): callia.ShapeName A Material shape in place of the rounded rectangle; morphs when it changes and animate has shape
---@field border? number|fun(): number Width inside the edge
---@field border_color? callia.Color|fun(): callia.Color
---@field border_dash? number|{ [1]: number, [2]: number } A dashed border: dash and gap
---@field ring? number|fun(): number Selection: a ring this wide, ring_gap outside the edge
---@field ring_color? callia.Color|fun(): callia.Color The ring's colour, primary by default
---@field ring_gap? number|fun(): number From the edge to the ring, 2 by default; below 0 it lies over the edge
---@field opacity? number|fun(): number 0 to 1, multiplied down the tree
---@field clip? boolean|fun(): boolean Cut the children to this widget's shape
---@field shadow? callia.Shadow|fun(): callia.Shadow
---@field translate_x? number|fun(): number Drawn moved; layout doesn't see it
---@field translate_y? number|fun(): number
---@field scale? number|fun(): number
---@field rotation? number|fun(): number Degrees, about the origin
---@field origin_x? number|fun(): number What scale, rotation, skews and tilt turn about, as a fraction of the widget (0.5)
---@field origin_y? number|fun(): number
---@field skew_x? number|fun(): number Degrees, ±80
---@field skew_y? number|fun(): number
---@field tilt? number|fun(): number Degrees, ±90, about the vertical axis in perspective
---@field perspective? number|fun(): number The eye's distance, 1000 by default
---@field reveal? number|fun(): number 0 to 1: a circle growing from (reveal_x, reveal_y)
---@field reveal_x? number|fun(): number
---@field reveal_y? number|fun(): number
---@field id? string|number Keeps a widget's animation when its place changes; the target of callia.focus
---@field travel? string One thing wherever it's built: its edges spring from where the widget of this name was drawn last, in any parent (a selection indicator)
---@field animate? callia.Motion|table<string, callia.Motion> Every property, or by property (`position` slides it between places, `travel` sets travel's spring)
---@field enter? callia.Looks Where it comes in from
---@field exit? callia.Looks Where it leaves to
---@field hovered? callia.Looks While the pointer is over it
---@field pressed? callia.Looks While a button is held on it
---@field cursor? callia.Cursor
---@field on_click? fun(button: callia.Button)
---@field on_press? fun(button: callia.Button)
---@field on_release? fun(button: callia.Button)
---@field on_scroll? fun(down: number, right: number) Wheel steps, negative up or left
---@field on_hover? fun(inside: boolean)
---@field on_motion? fun(x: number, y: number) The pointer moving over it, in px from its top left corner
---@field on_drag? fun(x: number, y: number, phase: "start"|"move"|"end", surface_x: number, surface_y: number) Fractions of the widget, for sliders; then the pointer on the surface, not held to the widget
---@field on_key? fun(key: string, mods: callia.Mods, text: string?): boolean? Return true when it took the key
--- Text and Icon
---@field text? string|fun(): string
---@field icon? string|fun(): string A Material Symbol's name ("wifi") or a character
---@field font? string|fun(): string A fontconfig pattern
---@field size? number|fun(): number Pixels
---@field color? callia.Color|fun(): callia.Color
---@field bold? boolean|fun(): boolean
---@field italic? boolean|fun(): boolean
---@field weight? number|fun(): number A variable font's wght, 100 to 1000 (bold is 700); animates
---@field stretch? number|fun(): number Its wdth, a percentage; animates
---@field round? number|fun(): number Its ROND, 0 to 100; animates
---@field fill? number|fun(): number An Icon's FILL, 0 outlined to 1 filled; animates
---@field axes? table<string, number> Any other axis by its tag: { opsz = 36, GRAD = 50 }
---@field wrap? boolean|fun(): boolean Break at width or max_width
---@field max_lines? integer|fun(): integer Cut with … past that many
---@field marquee? boolean|number|fun(): (boolean|number) Wider than its width: moves along at this many px a second (true: 30)
---@field markup? boolean|fun(): boolean <b>, <i>, <u>, <a href>, <br> and entities
---@field link_color? callia.Color|fun(): callia.Color
---@field on_link? fun(url: string)
--- Image
---@field path? string|fun(): string?
---@field fit? "contain"|"cover"|"fill"|"center"|"screen"|fun(): string
---@field previous? string|fun(): string? The image a transition starts from
---@field map? string|fun(): string? wallpaper.map's kind of image, for the transition
---@field progress? number|fun(): number 0 to 1, the transition from previous
---@field transition? "ink"|"pencil"|"cutout"|"fade"|"wipe"|"iris"|"blinds"|"shatter"|"swirl"|"zoom"|"glitch"|"tiles"|"ripple"|"vortex"|"globe"|"galaxy"|"tornado"|"bloom"|"drift"|"hourglass"|"gather"|"focus"|"hologram"|"glass"|"recede"|"fog"|"dolly"|"sonar" How the transition from previous plays (ink needs map)
--- Arc
---@field from? number|fun(): number Fractions of the turn from the top, clockwise
---@field to? number|fun(): number
---@field thickness? number|fun(): number 4 by default
---@field track? callia.Color|fun(): callia.Color? Drawn under the whole ring; a Wave's flat part after progress
---@field amplitude? number|fun(): number An Arc's or a Wave's wave height in pixels; animates
---@field waves? number|fun(): number An Arc's waves around, 12
---@field wavelength? number|fun(): number A Wave's wave length in pixels, 32
---@field speed? number|fun(): number Waves a second it travels; 0 still
--- Input
---@field value? string|fun(): string What it holds; setting it replaces what's typed
---@field placeholder? string|fun(): string
---@field placeholder_color? callia.Color|fun(): callia.Color
---@field selection_color? callia.Color|fun(): callia.Color
---@field cursor_color? callia.Color|fun(): callia.Color
---@field focus? boolean|fun(): boolean It has the keyboard when the surface does
---@field secret? boolean|fun(): boolean A dot for each character
---@field select? integer[] { from, to }: characters chosen when the field is first made
---@field on_change? fun(text: string) After each edit by the user
---@field on_submit? fun(text: string) Enter
--- Scroll
---@field follow? string|integer|fun(): string|integer? Keep the widget with this id in view; with items, row i
---@field scrollbar? callia.Color|false|fun(): (callia.Color|false)
---@field fade? number|fun(): number Pixels the top and bottom edges fade over where there's more past them (style.edge_fade)
---@field items? any[]|fun(): any[] A Scroll of items: only the rows near what shows are built
---@field row? fun(item: any, i: integer): callia.Widget
---@field row_height? number
---@field key? fun(item: any): (string|number)
---@field start? integer Open at item i
--- Popup
---@field place? "below"|"above"|"right"|"left"|"pointer"
---@field offset? number 6 by default
---@field on_close? fun(why: "outside"|"scroll"|"escape"|string)
---@field passive? boolean Only shown, as a tooltip: no keyboard, no grab, the pointer goes through

---@class callia.LayerProps: callia.Props
---@field layer? "background"|"bottom"|"top"|"overlay"|fun(): string
---@field anchor? string|string[]|fun(): (string|string[]) An edge, a corner such as "top-left", "center", "fill", or a table of edges
---@field margin? callia.Padding|fun(): callia.Padding From the anchored edges
---@field exclusive? boolean|number|fun(): (boolean|number) Reserve the surface's thickness, or that much; -1 ignores other zones
---@field output? string|fun(): string "all" (one surface per output), an output's name, or "focused"
---@field namespace? string The layer surface's namespace, "callia" by default
---@field visible? boolean|fun(): boolean false plays the exits, then closes the surface
---@field input? boolean|"shape"|fun(): (boolean|"shape") false lets the pointer through; "shape" takes it only on widgets with handlers
---@field keyboard? "none"|"exclusive"|"on_demand"|fun(): string
---@field cover? boolean Follow whether a window is over the surface: screen.covered (livia)
---@field on_mods? fun(mods: callia.Mods) The modifiers held changed

---@class callia.WindowProps: callia.Props
---@field title? string|fun(): string
---@field app_id? string What the compositor's rules match
---@field size? number[] { width, height } to start at
---@field min_size? number[]
---@field decorations? boolean false: no title bar from the compositor; the window draws its own (ui.title_bar) and its edges resize it

---The surface: a component's root, and only the root.
---@param props callia.LayerProps
---@return callia.Widget
function Layer(props) end
---An app's root: a window of its own.
---@param props callia.WindowProps
---@return callia.Widget
function Window(props) end
---Children over each other, centered by default.
---@param props callia.Props
---@return callia.Widget
function Box(props) end
---@param props callia.Props
---@return callia.Widget
function Stack(props) end
---Children side by side.
---@param props callia.Props
---@return callia.Widget
function Row(props) end
---Children one under another.
---@param props callia.Props
---@return callia.Widget
function Column(props) end
---Empty space that grows (grow = 1).
---@param props callia.Props
---@return callia.Widget
function Spacer(props) end
---Text: one line, or wrapped, with markup and links.
---@param props callia.Props
---@return callia.Widget
function Text(props) end
---A glyph from the icon font.
---@param props callia.Props
---@return callia.Widget
function Icon(props) end
---A PNG, JPEG, GIF (first frame) or SVG.
---@param props callia.Props
---@return callia.Widget
function Image(props) end
---A ring's stretch, as a gauge.
---@param props callia.Props
---@return callia.Widget
function Arc(props) end
---A one-line text field.
---@param props callia.Props
---@return callia.Widget
function Input(props) end
---A column that scrolls, or a Scroll of items.
---@param props callia.Props
---@return callia.Widget
function Scroll(props) end
---A column whose children come in, go out and move animated (give each an id).
---@param props callia.Props
---@return callia.Widget
function List(props) end
---A column in a popup of its own, next to the widget it's in: a menu.
---@param props callia.Props
---@return callia.Widget
function Popup(props) end

---@class callia.State<T>
---@field value any Read in a binding to follow it; set from handlers and timers
---A cell: bindings that read .value build again when it's set.
---@param value any
---@return callia.State
function state(value) end

---@class callia.SpringOptions
---@field stiffness? number 300
---@field damping? number 30; less overshoots
---@field delay? number Seconds each move waits before it starts
---A physical spring.
---@param options? callia.SpringOptions
---@return callia.Spring
function spring(options) end

---@class callia.EaseOptions
---@field duration? number Seconds, 0.25
---@field curve? "linear"|"in"|"out"|"in-out"|"out-expo"|"out-back"|number[] Or { x1, y1, x2, y2 } as CSS's cubic-bezier
---@field delay? number Seconds each move waits before it starts
---A fixed-length tween; ease(0.4) is ease { duration = 0.4 }.
---@param options? callia.EaseOptions|number
---@return callia.Ease
function ease(options) end

---@class callia.Timer
local Timer = {}
function Timer:stop() end

---@class callia
---@field version string
---@field directory? string The components' directory
callia = {}
---The color with its alpha multiplied by a.
---@param color callia.Color
---@param a number
---@return callia.Color
function callia.alpha(color, a) end

---Every Material role of the scheme for seed, by theme's names.
---@param seed callia.Color
---@param dark? boolean The mode's by default
---@param variant? "tonal_spot"|"neutral"|"vibrant"|"expressive"|"monochrome"
---@return table<string, callia.Color>
function callia.scheme(seed, dark, variant) end
---Between two colors: t = 0 is a, 1 is b.
---@param a callia.Color
---@param b callia.Color
---@param t number
---@return callia.Color
function callia.mix(a, b, t) end
---A line on stderr with the file and line.
function callia.log(...) end
---A state that keeps its value when the file is saved.
---@param name string
---@param value nil|boolean|number|string
---@return callia.State
function callia.keep(name, value) end
---@param seconds number
---@param f fun()
---@return callia.Timer
function callia.every(seconds, f) end
---@param seconds number
---@param f fun()
---@return callia.Timer
function callia.after(seconds, f) end
---f(now, before) when what source() returns changes; not for the first value.
---@param source fun(): any
---@param f fun(now: any, before: any)
function callia.on_change(source, f) end
---f(word, ...) gets what `callia msg NAME word ...` sends.
---@param f fun(word: string?, ...: string)
function callia.on_message(f) end
---The widget with this id takes the keyboard's focus after the next build.
---@param id string|number
function callia.focus(id) end
---Where the widget with this id is on its output, as last laid out; nil when it isn't shown.
---@param id string
---@return { x: number, y: number, width: number, height: number, output_width: number, output_height: number, area: { x: number, y: number, width: number, height: number }, scroll: number? }?
function callia.bounds(id) end
---In an app: close its window and end it.
function callia.quit() end
---Run another app of callia-picker's: "settings", "picker" or one of your own.
---@param name string
---@param argument? string The first of its callia.args; it can't start with -
function callia.app(name, argument) end
---The displays connected, from left to right, in logical pixels; here: this app's surface is on it.
---@return { name: string, description?: string, x: integer, y: integer, width: integer, height: integer, here: boolean }[]
function callia.displays() end
---In an app with its own title bar: move the window with the pointer (from a press or a drag), open the
---compositor's window menu, minimize, or maximize and back.
---@param what "move"|"menu"|"minimize"|"maximize"
function callia.window(what) end
---Hand words to another component's on_message, on the loop's next turn.
---@param name string
---@param word string
function callia.send(name, word, ...) end

clock = {}
---The time as strftime has it; a binding reading it follows the minute, or the second when the format shows seconds.
---@param format string
---@return string
function clock.format(format) end
---Seconds since 1970; a binding reading it builds again each second.
---@return number
function clock.time() end

exec = {}
---A state with the command's output, run through sh every s seconds (5).
---@param command string
---@param seconds? number
---@return callia.State
function exec.poll(command, seconds) end
---A state with the last line a long-running command printed; started again when it quits.
---@param command string
---@return callia.State
function exec.watch(command) end
---Start a command; with f, called with everything it printed and its exit status when it ends.
---@param command string
---@param f? fun(output: string, status: integer)
function exec.run(command, f) end

files = {}
---A state with the file's text (up to 1 MiB), nil when missing; read again when it changes.
---@param path string
---@return callia.State
function files.read(path) end

fonts = {}
---The installed font families, sorted; "mono" for the monospaced ones.
---@param kind? "mono"
---@return string[]
function fonts.families(kind) end

---@class callia.Theme
---@field background callia.Color
---@field foreground callia.Color
---@field accent callia.Color
---@field highlight callia.Color
---@field muted callia.Color
---@field selection_background callia.Color
---@field selection_foreground callia.Color
---@field border_active callia.Color
---@field border_inactive callia.Color
---@field urgent callia.Color
---@field sans string The interface font
---@field font string The monospace font
---@field font_size number
---@field icon_font string
---@field glass boolean
---@field tint number
---@field blur number
---@field opacity number
---@field roundness number
---@field danger callia.Color The scheme's error unless [style] danger names one
---@field mode "dark"|"light"
---@field dark boolean
---@field light_at string "HH:MM": when auto turns light today (sunrise unless [style] light is set)
---@field dark_at string "HH:MM": when it turns dark (sunset unless [style] dark is set)
--- Material 3's roles for the mode
---@field primary callia.Color
---@field on_primary callia.Color
---@field primary_container callia.Color
---@field on_primary_container callia.Color
---@field inverse_primary callia.Color
---@field secondary callia.Color
---@field on_secondary callia.Color
---@field secondary_container callia.Color
---@field on_secondary_container callia.Color
---@field tertiary callia.Color
---@field on_tertiary callia.Color
---@field tertiary_container callia.Color
---@field on_tertiary_container callia.Color
---@field error callia.Color
---@field on_error callia.Color
---@field error_container callia.Color
---@field on_error_container callia.Color
---@field surface callia.Color
---@field surface_dim callia.Color
---@field surface_bright callia.Color
---@field surface_container_lowest callia.Color
---@field surface_container_low callia.Color
---@field surface_container callia.Color
---@field surface_container_high callia.Color
---@field surface_container_highest callia.Color
---@field on_surface callia.Color
---@field surface_variant callia.Color
---@field on_surface_variant callia.Color
---@field outline callia.Color
---@field outline_variant callia.Color
---@field inverse_surface callia.Color
---@field inverse_on_surface callia.Color
---@field scrim callia.Color
---@field shadow callia.Color
theme = {}

---@class callia.Screen
---@field name? string The output this build is for; nil for "focused" and outside bindings
---@field width? integer What callia's bars leave of the output, logical pixels
---@field height? integer
---@field x? integer Where that area starts on the output
---@field y? integer
---@field output_width? integer The whole output
---@field output_height? integer
---@field active boolean An app's Window is focused
---@field maximized boolean An app's Window is maximized, fullscreen or tiled
---@field covered? boolean A window over this surface, for a Layer with cover; nil when not known
screen = {}

---@class callia.ButtonColors
---@field background callia.Color
---@field hovered callia.Color
---@field text callia.Color

---@class callia.Style The shared look, from the Material scheme and callia.conf's [style] (lib/style.lua)
---@field font string
---@field mono string
---@field icons string
---@field mode "dark"|"light"
---@field dark boolean
---@field container_low callia.Color
---@field container_lowest callia.Color
---@field strong_outline callia.Color
---@field primary_container callia.Color
---@field on_primary_container callia.Color
---@field secondary callia.Color
---@field on_secondary callia.Color
---@field secondary_container callia.Color
---@field on_secondary_container callia.Color
---@field tertiary callia.Color
---@field on_tertiary callia.Color
---@field tertiary_container callia.Color
---@field on_tertiary_container callia.Color
---@field danger_container callia.Color
---@field on_danger_container callia.Color
---@field inverse callia.Color
---@field on_inverse callia.Color
---@field inverse_primary callia.Color
---@field hover fun(container: callia.Color, content: callia.Color): callia.Color Material's 8% state layer
---@field press fun(container: callia.Color, content: callia.Color): callia.Color Its 12%
---@field tone fun(t: number): callia.Color The background toward the foreground, 0 to 1
---@field surface callia.Color
---@field window callia.Color An app window's background, solid
---@field container callia.Color
---@field container_high callia.Color
---@field on_surface callia.Color
---@field on_variant callia.Color
---@field outline callia.Color
---@field primary callia.Color
---@field on_primary callia.Color
---@field danger callia.Color
---@field on_danger callia.Color
---@field clear callia.Color
---@field scrim callia.Color
---@field glass boolean
---@field glass_tint callia.Color
---@field shadow callia.Shadow
---@field shadow_high callia.Shadow
---@field quick callia.Spring Presses, small moves: motion.fast_spatial
---@field slide callia.Spring Surfaces coming and going: motion.default_spatial
---@field soft callia.Spring Colours: motion.default_effects
---@field morph callia.Spring|false Shapes: motion.default_spatial, or false (they jump) with reduced motion
---@field motion { fast_spatial: callia.Spring, default_spatial: callia.Spring, slow_spatial: callia.Spring, fast_effects: callia.Spring, default_effects: callia.Spring, slow_effects: callia.Spring } Material 3 Expressive's springs
---@field reduced_motion boolean [style] reduced_motion
---@field stagger_from table The enter of a staggered list's items
---@field stagger fun(i: integer, t?: table): table The animate of a list's i-th item, coming in after the one before
---@field round fun(radius: number): number A radius by [style] roundness
---@field type table<string, { size: number, weight: number, stretch?: number, round?: number }> Material's type scale: display_large … label_small, each with _emphasized, plus digits and digits_bold
---@field text fun(kind: string, t: callia.Props|string): callia.Widget A Text in one of style.type's styles; what t sets wins
---@field button fun(kind: "filled"|"tonal"|"danger"|"text"): callia.ButtonColors
---@field frost fun(radius: number): callia.Widget? Frosted glass, first in a surface's Box that only the wallpaper is behind
style = {}

---@class callia.Workspace
---@field index integer
---@field active boolean
---@field occupied boolean
---@field urgent boolean
---@field focused boolean
---@field windows integer

---@class callia.Window
---@field id integer
---@field title string
---@field app_id string
---@field focused boolean
---@field minimized boolean
---@field maximized boolean
---@field fullscreen boolean
---@field floating? boolean
---@field urgent boolean
---@field recent number Higher for the more recently focused
---@field thumbnail? string An image name for Image
---@field thumbnail_width? integer
---@field thumbnail_height? integer

compositor = {}
---@return callia.Workspace[]
function compositor.workspaces() end
---The focused window on the screen.
---@return callia.Window?
function compositor.window() end
---@return string
function compositor.layout() end
---@return boolean
function compositor.focused() end
---Whether the compositor's workspace protocol is there and ready.
---@return boolean
function compositor.available() end
---@param i integer
function compositor.view(i) end
---@param i integer
function compositor.toggle_view(i) end
---@param i integer
function compositor.move_window(i) end
---@param i integer
function compositor.set_layout(i) end
---livia's mode, or nil under another compositor.
---@return "floating"|"tiling"|nil
function compositor.mode() end
---@param name "floating"|"tiling"
function compositor.set_mode(name) end
---@return callia.Window[]
function compositor.windows() end
---@param id integer
function compositor.focus(id) end
---@param id integer
function compositor.minimize(id) end
---@param id integer
function compositor.restore(id) end
---@param id integer
function compositor.close(id) end
---@param id integer
function compositor.capture(id) end
function compositor.release_captures() end
---@return boolean
function compositor.can_capture() end

---@class callia.DisplayMode
---@field width integer
---@field height integer
---@field refresh number Hz, 0 when unknown
---@field preferred boolean

---@class callia.Display
---@field name string The output's name, as livia.conf's [monitor] names it
---@field description string?
---@field make string?
---@field model string?
---@field enabled boolean
---@field width integer? The mode in use, when on
---@field height integer?
---@field refresh number?
---@field scale number
---@field x integer
---@field y integer
---@field transform integer 0 to 7, as wl_output's: 1 is 90°, 4 flipped
---@field physical_width integer mm
---@field physical_height integer mm
---@field modes callia.DisplayMode[]

---Every output, on or off, with its modes (wlr-output-management); nil
---before the compositor has said, or where it can't.
---@return callia.Display[]?
function compositor.displays() end

---@class callia.AudioDefault
---@field volume number 1 is 100%
---@field muted boolean
---@field name string
---@field present boolean

---@class callia.AudioDevice
---@field id integer
---@field name string
---@field kind "speaker"|"headphones"|"headset"|"hdmi"|"bluetooth"|"usb"|"microphone"
---@field volume number
---@field muted boolean
---@field default boolean
---@field playing boolean
---@field meter? integer

---@class callia.AudioStream
---@field id integer
---@field app string
---@field title string
---@field icon? string
---@field volume number
---@field muted boolean
---@field output integer
---@field playing boolean
---@field adjustable boolean

---@class callia.AudioCard
---@field id integer
---@field name string
---@field profile string
---@field profiles { name: string, label: string, available: boolean }[]

---@class callia.Audio
---@field output callia.AudioDefault
---@field input callia.AudioDefault
audio = {}
---@param v number
function audio.set_volume(v) end
---@param d number Stops at 100%
function audio.change_volume(d) end
---@param b boolean
function audio.set_muted(b) end
function audio.toggle_muted() end
---@param v number
function audio.set_input_volume(v) end
---@param d number
function audio.change_input_volume(d) end
---@param b boolean
function audio.set_input_muted(b) end
function audio.toggle_input_muted() end
---@return callia.AudioDevice[]
function audio.outputs() end
---@param options? { monitors: boolean }
---@return callia.AudioDevice[]
function audio.inputs(options) end
---@return callia.AudioStream[]
function audio.streams() end
---@return callia.AudioCard[]
function audio.cards() end
---The peak level of a device's meter now, 0 to 1.
---@param id integer
---@return number?
function audio.meter(id) end
---@param kind "output"|"input"|"stream"
---@param id integer
---@param v number Up to 1.5
function audio.set_level(kind, id, v) end
---@param kind "output"|"input"|"stream"
---@param id integer
---@param b? boolean Toggles when nil
function audio.set_mute(kind, id, b) end
---@param kind "output"|"input"
---@param id integer
function audio.set_default(kind, id) end
---@param id integer
---@param output integer
function audio.move_stream(id, output) end
---@param card integer
---@param name string
function audio.set_profile(card, name) end

---@class callia.Media
---@field present boolean
---@field player? string
---@field status "playing"|"paused"|"stopped"
---@field playing boolean
---@field title? string
---@field artist? string
---@field album? string
---@field art? string The cover's path: a local file, or a web cover once fetched
---@field art_url? string
---@field length? number Seconds
---@field position? number Seconds; moves while it plays
---@field seed? callia.Color The cover's seed colour
---@field can_next? boolean
---@field can_previous? boolean
---@field can_seek? boolean
media = {}

---@return boolean ok, string? why
function media.play_pause() end
---@return boolean ok, string? why
function media.next() end
---@return boolean ok, string? why
function media.previous() end
---@param seconds number
---@return boolean ok, string? why
function media.seek(seconds) end

---@class callia.Battery
---@field present boolean
---@field percent number
---@field status string
---@field charging boolean
---@field plugged boolean
---@field seconds? number Until empty or full
battery = {}

---@class callia.Network
---@field present boolean
---@field connected boolean
---@field kind "wifi"|"ethernet"|"other"|"offline"
---@field ssid? string
---@field strength? number
---@field wifi { ready: boolean, present: boolean, enabled: boolean, hardware: boolean }
---@field attempt? { ssid: string, state: "connecting"|"failed", needs_password: boolean }
---@field notice? string What the last action came to, for 6 s
network = {}
---@return { ssid: string, strength: number, security: string, secure: boolean, saved: boolean, connected: boolean, connecting: boolean, band: string }[]
function network.networks() end
---@param b boolean
---@return boolean ok, string? why
function network.set_wifi(b) end
---@return boolean ok, string? why
function network.scan() end
---@param ssid string
---@param password? string
---@return boolean ok, string? why
function network.connect(ssid, password) end
---@return boolean ok, string? why
function network.disconnect() end
---@param ssid string
---@return boolean ok, string? why
function network.forget(ssid) end
function network.dismiss() end

---@class callia.BluetoothDevice
---@field id string
---@field name string
---@field icon string
---@field address string
---@field paired boolean
---@field connected boolean
---@field trusted boolean
---@field battery? number
---@field busy? "connecting"|"disconnecting"|"pairing"

---@class callia.Bluetooth
---@field present boolean
---@field powered boolean
---@field connected integer
---@field device? string
---@field battery? number
---@field scanning boolean
---@field prompt? { kind: "confirm"|"authorize"|"display"|"pin"|"passkey", id: string, device: string, code?: string, service?: string, entered?: integer }
---@field notice? string
bluetooth = {}
---@return callia.BluetoothDevice[]
function bluetooth.devices() end
---@param b boolean
---@return boolean ok, string? why
function bluetooth.set_powered(b) end
---@param b boolean
---@return boolean ok, string? why
function bluetooth.scan(b) end
---@param id string
function bluetooth.connect(id) end
---@param id string
function bluetooth.disconnect(id) end
---@param id string
function bluetooth.pair(id) end
---@param id string
function bluetooth.forget(id) end
---@param yes boolean
---@param text? string
function bluetooth.answer(yes, text) end

---@class callia.Notification
---@field id integer
---@field app string
---@field summary string
---@field body string Markup
---@field image? string
---@field icon? string
---@field desktop? string
---@field urgency integer
---@field actions { key: string, label: string }[]
---@field default? string
---@field resident boolean
---@field time number
---@field unread boolean
---@field open boolean

---@class callia.Notifications
---@field present boolean
---@field dnd boolean
---@field unread integer
---@field count integer
---@field waiting integer
---@field viewing boolean
notifications = {}
---@return callia.Notification[]
function notifications.popups() end
---@return callia.Notification[]
function notifications.history() end
---@param id integer
function notifications.dismiss(id) end
function notifications.dismiss_all() end
---@param id integer
---@param key? string "default" when nil
function notifications.invoke(id, key) end
function notifications.clear() end
---@param b boolean
function notifications.set_dnd(b) end
function notifications.toggle_dnd() end
---@param b boolean
function notifications.hold(b) end
---@param b boolean
function notifications.set_viewing(b) end
---@param options { timeout?: number, max_visible?: integer, history?: integer }
function notifications.setup(options) end
---@param url string
function notifications.open_link(url) end

---@class callia.Polkit
---@field request? { action: string, message: string, icon?: string, command?: string, user: string, real_name?: string, prompt?: string, echo: boolean, error?: string, info?: string, busy: boolean, serial: integer, waiting: integer }
polkit = {}
---@param text string
---@return boolean
function polkit.respond(text) end
function polkit.cancel() end

---@class callia.Wallpaper
---@field soft? string The wallpaper small and blurred, for frosted glass
---@field map? string For Image's transition into wallpaper.image
---@field image? string The wallpaper decoded
---@field video? string Set to a video: its path, played over image (its poster frame)
---@field path? string
---@field mode "fill"|"fit"|"stretch"|"center"|"solid"
---@field background callia.Color
---@field owned boolean Whether callia draws it
---@field separate boolean A display can have its own ([wallpaper] displays = separate); the fields here are the shared one's
wallpaper = {}
---What a display shows, its own or the shared one: path, image, video, soft, map and mode. nil: the shared one.
---@param display? string
---@return callia.Wallpaper
function wallpaper.on(display) end
---A display's own wallpaper's path; nil when it shows the shared one.
---@param display string
---@return string?
function wallpaper.own(display) end
---The shared one there again.
---@param display string
function wallpaper.unset(display) end
---@return { path: string, name: string, hue?: number, neutral?: boolean, width?: integer, height?: integer }[]
function wallpaper.list() end
---@param path string
---@param soft? boolean|"tile" true: the blurred backdrop; "tile": a small one, for a wall of many
---@return string?
function wallpaper.thumbnail(path, soft) end
---It in two, for moving them apart: the image behind (what was in front filled in), the one in front
---(clear around it), and where the front starts, down from the top (0 to 1). nil until it's made,
---or when detection isn't installed or hasn't seen it yet (ask again later).
---@param path string
---@return string? back, string? front, number? top
function wallpaper.layers(path) end
---Detection, which finds what's in front and how near: done and total are bytes while downloading, else
---wallpapers; size the download's bytes; subjects false when there's too little memory for them.
---@return { state: "none"|"downloading"|"depths"|"working"|"waiting"|"ready"|"error", done: integer, total: integer, size: integer, subjects: boolean, why?: string }
function wallpaper.detection() end
---@param what "install"|"remove"|"start"|"stop"
---@return boolean
function wallpaper.detect(what) end
function wallpaper.rescan() end
---One wallpaper's file: its size in bytes, when it changed, and the picture's own size from its header.
---@param path string
---@return { bytes: integer, modified: integer, width?: integer, height?: integer }?
function wallpaper.info(path) end
---The shown wallpaper under a box of an output it fills (cropped to cover it).
---@return { color: string, luma: number, busy: number }?
function wallpaper.sample(x, y, w, h, output_w, output_h) end
---@param path string
---@param display? string On that display alone; without it, on all, those with their own too
---@return boolean ok, string? why
function wallpaper.set(path, display) end

---@class callia.Brightness
---@field present boolean
---@field percent number
brightness = {}
---@param p number
function brightness.set(p) end
---@param d number
function brightness.change(d) end

---@class callia.App
---@field id string
---@field desktop? string The desktop ID, for apps.launch and apps.app
---@field name string
---@field generic? string
---@field icon? string
---@field terminal boolean
---@field command string

apps = {}
---@param query string
---@param options? { limit?: integer, commands?: boolean }
---@return callia.App[] results, integer count
function apps.search(query, options) end
---@param id integer|string A search result's id, or a desktop ID such as "firefox"
---@return boolean ok, string? why
function apps.launch(id) end
---@param line string
---@return boolean ok, string? why
function apps.run(line) end
function apps.refresh() end
---@param name string
---@return string?
function apps.icon(name) end
---@param app_id string
---@return { name: string, icon?: string, desktop?: string }?
function apps.for_window(app_id) end
---@param desktop string A desktop ID, such as "org.gnome.Nautilus"
---@return { desktop: string, name: string, generic?: string, icon?: string }?
function apps.app(desktop) end

---@class callia.CalendarItem
---@field uid string
---@field collection string
---@field color string
---@field kind "event"|"task"
---@field summary? string
---@field start? integer Seconds since the epoch
---@field finish? integer
---@field all_day boolean
---@field location? string
---@field notes? string
---@field rrule? string
---@field recurring boolean
---@field instance? integer Which occurrence (range): its RECURRENCE-ID, else its start
---@field override? boolean (range) An occurrence changed on its own
---@field done? boolean
---@field due? integer
---@field completed? integer
---@field priority? integer 1 highest to 9
---@field order? integer
---@field categories string[]
---@field parent? string A subtask's task (RELATED-TO)
---@field alarms integer[] Reminders, minutes before the start (a task's due); saving replaces them

---@class callia.Calendar
---@field collections { id: string, name: string, color: string, events: boolean, tasks: boolean, alarm?: integer }[]
---@field problems { path: string, collection?: string, error: string }[] Files that can't be read
calendar = {}
---@param from integer
---@param to integer
---@return callia.CalendarItem[]
function calendar.range(from, to) end
---@param filter? { collection?: string, done?: boolean }
---@return callia.CalendarItem[]
function calendar.tasks(filter) end
---@param uid string
---@return callia.CalendarItem?
function calendar.item(uid) end
---@param path string
---@param from integer
---@param to integer
---@return callia.CalendarItem[]?, string?
function calendar.file(path, from, to) end
---@param item table Fields of callia.CalendarItem; uid to change one
---@return string uid
function calendar.save(item) end
---@param uid string
---@param done? boolean
---@return string uid
function calendar.done(uid, done) end
---@param uid string
---@return boolean
function calendar.delete(uid) end
---@param t { id: string, name?: string, color?: string, holds?: "events"|"tasks"|"both", alarm?: integer|false }
function calendar.collection(t) end
--- One occurrence of a repeating item gone (an EXDATE), and its override if any.
---@param uid string
---@param instance integer The occurrence, as range gives it
---@return boolean
function calendar.exclude(uid, instance) end
--- A task typed in plain words: "buy milk tomorrow 17:00 #home !!".
---@param text string
---@param now? integer
---@return { title: string, due?: integer, all_day?: boolean, priority?: integer, tags: string[], spans: { from: integer, to: integer, kind: "when"|"priority"|"tag" }[] }
function calendar.parse(text, now) end
--- The series cut at an occurrence: copied whole from it on under a new uid, the old one ending before it.
---@param uid string
---@param instance integer
---@return string uid The new series
function calendar.split(uid, instance) end
--- Its file as it is now, and the file's path; to put back with write_raw.
---@param uid string
---@return string? text, string? path
function calendar.raw(uid) end
---@param path string
---@param text string
function calendar.write_raw(path, text) end
