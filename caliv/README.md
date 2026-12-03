# caliv

The desktop shell: one process that draws the panels on the edge of the
screen (the bar, and later the launcher, popups and panels), where each panel
is a Lua file that's reloaded the moment it's saved. It takes after
Quickshell. The plan, 0.1 to 1.0, is in
[docs/caliv-roadmap.md](../docs/caliv-roadmap.md).

This is 0.3: pointer input, the compositor, audio, battery, network,
Bluetooth and notification services, and a new bar
([shell/bar.lua](shell/bar.lua)) to replace `bar`. Popups, the keyboard,
the launcher and the OSD come in 0.4.

## Build and install

```sh
make
make install PREFIX=~/.local
```

Needs wayland-client, wayland-egl, EGL and GLES 2 (Mesa), Lua 5.4 (`lua54`),
wayland-protocols, wlr-protocols, freetype2, fontconfig, libpng, libjpeg,
libpulse (PipeWire's pipewire-pulse serves it) and libsystemd (sd-bus).

## Usage

```text
caliv [-d DIRECTORY]
caliv --snapshot COMPONENT.lua OUT.png [-w WIDTH] [-H HEIGHT] [-s SCALE]
```

`caliv` loads every `*.lua` in `~/.config/caliv/` (or `DIRECTORY`) in name
order and draws each on its layer surfaces. On the first start, when that
directory doesn't exist, it's created with the shipped `bar.lua`
([shell/bar.lua](shell/bar.lua)).

- **Saving a file reloads that component** and nothing else. Adding a file
  loads it; removing or renaming it away closes it.
- **A component that fails keeps its last working version on screen** with
  an outline in the palette's urgent color, and a panel at the top right of
  the focused output, below the bars, names the file and the error, such as
  `bar.lua:12: '}' expected` or `bar.lua: Layer > Row > Text: unknown
  property "colr"`. The panel stays 5 seconds, with a bar along its bottom
  that shrinks as the time runs out, then fades; each new failure shows it
  again. The outline stays until the file loads. Errors go to stderr too.
  An error in a timer or a callback shows the same way, once per distinct
  message, and the component keeps running.
- **Limits:** loading, each build and each callback are stopped after 50 ms
  (`while true do end` can't hang the shell), and a component may use 64 MiB.
- **The palette** is wall's (`~/.cache/wall/colors.conf`). When it changes,
  bindings that read `theme` build again; a file that read `theme` outside a
  binding (as `pill` below does) runs again from the start.
- **`caliv.conf`**, beside the components, is read at start and on save:

  ```ini
  [animation]
  speed = 1       # 2 is twice as fast; from 0.05 to 20
  enabled = true  # false: everything jumps straight to its value
  ```

`--snapshot` draws one component offscreen into a PNG, without a compositor
(through Mesa's surfaceless EGL), and exits: for checking a component, or
caliv itself, without touching the screen. A bar anchored on both sides is
drawn 1280 wide unless `-w` says otherwise.

## Writing components

A component is a Lua file that returns one `Layer`. Widgets are functions
that take a table: properties by name, children in order.

```lua
return Layer {
  anchor = "top", height = 28, exclusive = true,
  background = caliv.alpha(theme.background, 0.9),
  padding = { 0, 6 },

  Row {
    gap = 6,
    Text { "caliv", bold = true, color = theme.accent },
    Spacer {},
    Text { function() return clock.format("%H:%M") end },
  },
}
```

### Widgets

| Widget | What it is |
|---|---|
| `Layer` | The surface: the root, and only the root. Lays its children over each other, stretched to fill it |
| `Box`, `Stack` | Children over each other, centered by default |
| `Row`, `Column` | Children side by side, or one under another |
| `Spacer` | Empty space that grows (`grow = 1`) |
| `Text { "text" }` | One line of text |
| `Icon { "\u{f028}" }` | A glyph from the icon font (Nerd Font symbols) |
| `Image { "~/path.png" }` | A PNG, JPEG or GIF (first frame) |

A child can be `nil` or `false`, so `muted and Icon { … }` works, or a
function (a binding) that returns a widget, `nil`, or a list of widgets.

### Properties

Every widget:

| Property | Value |
|---|---|
| `width`, `height` | Logical pixels; from the content when left out |
| `min_width`, `min_height`, `max_width`, `max_height` | Limits |
| `grow` | Share of the free space along the parent row or column |
| `padding` | A number, or `{ vertical, horizontal }`, `{ top, horizontal, bottom }`, `{ top, right, bottom, left }` |
| `gap` | Space between a row's or column's children |
| `align` | Children across the main axis (a box: both): `start`, `center`, `end`, `stretch` |
| `justify` | Children along the main axis when nothing grows: `start`, `center`, `end`, `between` |
| `self` | This widget's own `align`, overriding the parent's |
| `background` | A color |
| `gradient` | `{ "#from", "#to", angle = 90 }`, in place of `background`; 0° runs left to right, 90° top to bottom |
| `radius` | Corner radius: a number or `{ top-left, top-right, bottom-right, bottom-left }` |
| `border`, `border_color` | Width inside the edge, and its color (the palette's `border_active` by default) |
| `opacity` | 0 to 1, multiplied down the tree |
| `clip` | `true` cuts the children to this widget's rectangle |
| `shadow` | `{ x = 0, y = 2, blur = 8, spread = 0, color = "#00000059" }`, each optional; follows the radius |
| `translate_x`, `translate_y` | Drawn moved by this much; layout doesn't see it |
| `scale`, `rotation` | Drawn scaled, and turned by degrees, about the widget's center; children follow |
| `id` | A name that keeps a widget's animation when its place changes, as in a list |
| `animate`, `enter`, `exit` | See [Animation](#animation) |

`Text`: `text` (or the first entry), `font` (a fontconfig pattern, default
`theme.font`), `size` (pixels, default `theme.font_size`), `color` (default
`theme.foreground`), `bold`, `italic`. `Icon`: `icon`, `font` (default
`theme.icon_font`), `size`, `color`. `Image`: `path` (or the first entry),
`fit`: `contain` (default), `cover` or `fill`.

`Layer`:

| Property | Value |
|---|---|
| `layer` | `background`, `bottom`, `top` (default) or `overlay` |
| `anchor` | `top`, `bottom`, `left`, `right` (that whole edge), a corner such as `top-left`, `center`, `fill`, or a table of edges such as `{ "top", "left" }`. Default `top` |
| `width`, `height` | The surface's size; along an axis anchored on both sides it fills the output |
| `margin` | From the anchored edges, as `padding` |
| `exclusive` | `true` reserves the surface's thickness so windows don't cover it; a number reserves that much; -1 ignores other surfaces' zones |
| `output` | `all` (default: one surface per output), an output's name such as `eDP-1`, or `focused` |
| `namespace` | The layer surface's namespace, for compositor rules (default `caliv`) |
| `visible` | `false` plays the widgets' `exit` animations, then closes the surface; `true` opens it again with their `enter` (default `true`) |
| `input` | `false` lets the pointer through to what's below (default `true`) |

A component with `output = "all"` is built once per output: `screen.name`
is the output it's being built for (`nil` for `focused`, and outside
bindings), and the `compositor` functions answer for that output.

Colors are `"#rgb"`, `"#rrggbb"` or `"#rrggbbaa"`.

### The pointer

| Property | Value |
|---|---|
| `on_click = function(button)` | A press and release on the widget; `button` is `"left"`, `"right"`, `"middle"`, `"back"` or `"forward"` |
| `on_press`, `on_release` | The same, for each half |
| `on_scroll = function(down, right)` | Wheel steps (negative up or left); a touchpad's every 24 px |
| `on_hover = function(inside)` | The pointer came onto the widget (or a child), or left |
| `hovered = { ... }`, `pressed = { ... }` | Values that apply while the pointer is over it, or a button is held on it: anything `animate` takes, such as `{ background = "#313244", scale = 0.95 }`. With `animate`, they ease in and out |
| `cursor` | `default`, `pointer`, `text`, `grab` or `not-allowed`; widgets with `on_click` show `pointer` |

The deepest widget with a handler gets the event; one with `on_click` under
another gets the click, the outer one still gets its `on_scroll`. Handlers
are callbacks: they can set states and call actions, and run under the same
50 ms limit. Clicking the error panel dismisses it.

### Services

Read in a binding, these build the component again when they change.

| Name | What it is |
|---|---|
| `compositor.workspaces()` | A list of `{ index, active, occupied, urgent, focused, windows }`, for the screen |
| `compositor.window()` | The focused window on the screen, `{ title, app_id, fullscreen, floating }`, or `nil` |
| `compositor.layout()`, `compositor.focused()` | The layout's symbol, such as `[]=`; whether the screen has focus |
| `compositor.view(i)`, `toggle_view(i)`, `move_window(i)`, `set_layout(i)` | Show workspace `i` alone; add or take it from the view; move the focused window there; dwl's layout by number |
| `audio.output.volume`, `.muted`, `.name`, `.present` | The default output (1 is 100%); `audio.input` the same for the microphone |
| `audio.set_volume(v)`, `change_volume(d)`, `set_muted(b)`, `toggle_muted()` | Change it; `change_volume` stops at 100%. `set_input_volume` and the rest for the microphone |
| `battery.present`, `.percent`, `.status`, `.charging`, `.plugged`, `.seconds` | The batteries together; `seconds` until empty or full, when known |
| `network.present`, `.connected`, `.kind`, `.ssid`, `.strength` | NetworkManager's primary connection: `kind` is `wifi`, `ethernet`, `other` or `offline` |
| `bluetooth.present`, `.powered`, `.connected`, `.device`, `.battery` | The first adapter; `connected` counts devices, `device` is the first one's name |
| `notifications.present`, `.dnd`, `.unread` | notify's do not disturb and unread count |

The compositor service speaks dwl's IPC (`dwl-ipc-unstable-v2`); on the new
compositor it will speak ext-workspace and foreign toplevels, and components
won't see the difference. Actions are refused in bindings: call them from
handlers and timers. Network, Bluetooth and notifications are read-only
until caliv 0.5; until then the bar opens `net`, `blue` and
`notify history` for changes.

### What a component can use

| Name | What it is |
|---|---|
| `theme.background`, `.foreground`, `.accent`, `.highlight`, `.muted`, `.selection_background`, `.selection_foreground`, `.border_active`, `.border_inactive`, `.urgent` | The palette, as colors |
| `theme.font`, `theme.font_size`, `theme.icon_font` | `monospace`, 14, `Symbols Nerd Font Mono` |
| `caliv.alpha(color, a)` | The color with its alpha multiplied by `a` |
| `caliv.mix(a, b, t)` | Between two colors: `t` = 0 is `a`, 1 is `b` |
| `caliv.log(...)`, `print(...)` | A line on stderr with the file and line |
| `caliv.version` | `"0.3.0"` |

Lua's standard libraries are all there (`os.date`, `string`, `io`, …). Each
component runs in its own Lua state, which stays alive while it's loaded, so
one can't reach another's globals.

### Live values

Any property, a `Text`'s text, a child, or a `Layer` setting can be a
function: a **binding**. caliv calls it while building, notes what it read,
and builds the component again when any of that changes. Values that change
live in **states**:

```lua
local count = state(0)
caliv.every(1, function() count.value = count.value + 1 end)

return Layer {
  Text { function() return "ticks: " .. count.value end },
}
```

| Name | What it is |
|---|---|
| `state(value)` | A cell: read and write `.value`. Bindings that read it build again when it's set |
| `caliv.keep("name", value)` | A state that keeps its value when the file is saved (nil, booleans, numbers, strings) |
| `clock.format("%H:%M")` | The time, as `strftime` has it. Read in a binding, it builds again when the minute turns, or each second when the format shows seconds (`%S`, `%T`, `%s`, …) |
| `clock.time()` | Seconds since 1970; a binding that reads it builds again each second |
| `caliv.every(s, f)`, `caliv.after(s, f)` | Call `f` every `s` seconds, or once; each returns a handle with `:stop()` |
| `exec.poll("cmd", s)` | A state with the command's output (trailing newlines removed), run through `sh` every `s` seconds (default 5) |
| `exec.watch("cmd")` | A state with the last line a long-running command printed, such as `vol --follow`; started again when it quits, waiting longer each time it quits quickly (up to 30 s) |
| `exec.run("cmd")` | Start a command and forget it |
| `files.read("~/path")` | A state with the file's text (up to 1 MiB), `nil` when it's missing; read again when it changes |

States, timers, commands and watched files are made at the top of the file
or in callbacks, not inside bindings, which would make a new one on every
build; doing so is an error that says so. Bindings only read: one that sets
a state is an error too. Commands run in their own process group and are
stopped when the component is saved, removed, or caliv quits.

### Animation

`animate` makes properties move to new values instead of jumping:

```lua
Box {
  width = function() return open.value and 200 or 40 end,
  animate = spring {},                       -- every property
  -- or by property:
  animate = { width = spring { stiffness = 260, damping = 24 }, opacity = ease { duration = 0.2 } },
  enter = { opacity = 0, translate_y = -10 }, -- where it comes in from
  exit = { opacity = 0, scale = 0.9 },        -- where it leaves to when the Layer hides
}
```

| | |
|---|---|
| `spring { stiffness = 300, damping = 30 }` | A physical spring: follows a moving target smoothly and keeps its speed when interrupted. Less damping overshoots |
| `ease { duration = 0.25, curve = "out" }` | A fixed-length tween. `curve`: `linear`, `in`, `out`, `in-out`, `out-expo`, `out-back`, or `{ x1, y1, x2, y2 }` as CSS's `cubic-bezier`. `ease(0.4)` is short for `ease { duration = 0.4 }` |
| `true` | `spring {}` |

What animates: `width`, `height`, `opacity`, `translate_x`, `translate_y`,
`scale`, `rotation`, `radius`, `border`, `background`, `color`,
`border_color`. A `width` or `height` from the content animates too, as the
content changes. A widget with `enter` and no `animate` eases in over 0.25 s.
A widget is followed across builds by its place in the tree, or by its `id`:
give widgets in a list an `id` so they keep their own animation when the
list changes.

`enter` plays when the widget first appears, including when the surface
opens. `exit` plays when the `Layer`'s `visible` turns false; the surface
closes when every exit has arrived. Setting it back to true while leaving
turns everything around from where it is.

## How it draws

One EGL context (OpenGL ES 3 when there is one, else 2) draws every surface.
Each widget is one quad through one shader: a rounded rectangle as a signed
distance, with its border, gradient and antialiased edge, or a texture for
text and images. Text is rendered by desk's fonts (with fontconfig's
fallback, so Nerd Font icons and other scripts work) into a texture per
string, at the output's scale; images are decoded by desk and mipmapped.
Shadows come from the same distance, blurred as a Gaussian would; moves,
scales and turns are a transform on each quad. Surfaces follow fractional
scale through the viewporter. Frames are paced by frame callbacks: one is
drawn per vertical refresh while something animates, and nothing is drawn
while nothing changes. Between changes caliv wakes only for the clock turns,
timers and commands components asked for, and every 30 s to drop textures
that are no longer drawn.

Not in 0.3, and when they come:

- Keyboard input and popups: 0.4.
- Without the compositor's cursor-shape protocol (dwl has it), the cursor
  over caliv's surfaces is whatever it was.
- Hit testing uses rectangles, not rounded corners.
- The whole surface is redrawn on a change; damage tracking and a glyph
  atlas are for 0.8, when there's a measured need.
- `clip` cuts to the rectangle (the box around a turned widget), not the
  rounded corners; `opacity` applies to each widget, so overlapping children
  of a faded parent show through each other. Both need layers drawn
  offscreen.
- A surface's size comes from the build, not from where an animation is: a
  surface sized by its content takes its new size at once while the content
  animates. A bar (full width, fixed height) isn't affected.
- An image's EXIF orientation isn't applied yet.

## Checks on dwl

Automated, in a headless dwl and offscreen (2026-12-03): the shipped bar
draws as designed; errors are reported with the file, line and widget for a
syntax error, an unknown property, a bad color, a plain table, a wrong root,
an endless loop and a 512 MiB allocation; saving resizes the bar in place,
a broken file brings up the error panel at the top right for 5 s (redrawn
every frame for its countdown, then closed; saving another file doesn't bring
it back) and fixing it takes it away, removing a file closes its surface; clean under ASan and UBSan with two outputs.

0.2, in a headless dwl and offscreen (2026-12-03): states, `caliv.keep`
across a save (a plain state starts over), timers, `exec.poll`,
`exec.watch` restarting a command that quits, and `vol --follow` through a
stand-in driving the bar's volume pill; hiding a Layer plays its exit (about
0.5 s for a default spring) and closes the surface, and showing it opens it
again; errors in timers and bindings reach the panel once each and the
component keeps its last tree; the new mistakes (a state made in a binding,
a binding setting a state, an unknown property or curve in `animate`) are
reported with the file and line or widget; shadows, rotation and scale draw
as expected; commands' processes are gone after quitting; clean under ASan
and UBSan apart from libdbus's leaks inside Mesa.

0.3, in a headless dwl with a virtual pointer (2026-12-03): hover, `hovered`
and `pressed` looks, left and right clicks, wheel scrolling and cursor shapes;
a bar on each of two outputs built for its own `screen`; the compositor
service's workspaces and layout, and clicks and scrolling on the new bar
switching dwl's workspaces; audio (through the session's PipeWire), battery,
network, Bluetooth and notify read live; clean under ASan and UBSan apart
from libdbus's leaks inside Mesa.

By hand, on the real session:

- [ ] `caliv` beside bar: the shipped bar appears on every output, sharp at
      the output's scale, and windows stay below it (exclusive zone)
- [ ] Edit `~/.config/caliv/bar.lua` and save: it redraws without flicker of
      the other components; change `height`: windows move to make room
- [ ] Save a mistake: the outline and the error panel appear, the last good
      version stays; fix it: both go away
- [ ] Change the wallpaper: the colors follow
- [ ] Unplug or turn off an external output, then plug it back: its surface
      goes and comes back
- [ ] Ctrl+C or `pkill caliv`: the surfaces go and windows take the space back
- [ ] The bar's clock turns over on the minute, and the volume chip follows
      `vol up`, `vol down` and `vol mute`
- [ ] Everything the old bar did: workspaces (click, right-click, scroll),
      the focused window, network (click opens net), Bluetooth (click opens
      blue), volume (scroll, click mutes, right-click opens the mixer),
      notifications (count, do not disturb, click for the history), clock
- [ ] With an external output: each bar shows its own output's workspaces
- [ ] Then: dwl starts caliv instead of bar (`dwl -s caliv`), and bar is
      retired
- [ ] Animations stay smooth at the output's refresh rate on the iGPU, and
      `powertop` shows caliv idle between minutes
