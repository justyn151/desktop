# caliv

The desktop shell: one process that draws the panels on the edge of the
screen (the bar, and later the launcher, popups and panels), where each panel
is a Lua file that's reloaded the moment it's saved. It takes after
Quickshell. The plan, 0.1 to 1.0, is in
[docs/caliv-roadmap.md](../docs/caliv-roadmap.md).

This is 0.1: the host. Components are drawn once each time they load; live
values, animation and input come in 0.2 and 0.3.

## Build and install

```sh
make
make install PREFIX=~/.local
```

Needs wayland-client, wayland-egl, EGL and GLES 2 (Mesa), Lua 5.4 (`lua54`),
wlr-protocols, freetype2, fontconfig, libpng and libjpeg.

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
  property "colr"`. It goes away when the file loads again. Errors go to
  stderr too.
- **That holds across restarts.** Each time a component loads, caliv keeps a
  copy of it in `~/.local/state/caliv/last-good/` (`$XDG_STATE_HOME`). If
  caliv starts while a file is broken, it shows that copy, with the outline
  and the error, until the file is fixed. Removing a component removes its
  copy. With `-d`, no copies are kept or used.
- **Limits:** a component that runs longer than 50 ms while loading is
  stopped (`while true do end` can't hang the shell), and one may use 64 MiB.
- **The palette** is wall's (`~/.cache/wall/colors.conf`). When it changes,
  every component is loaded again with the new `theme`.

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
    Text { os.date("%H:%M") },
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

A child can be `nil` or `false`, so `muted and Icon { … }` works. A property
can be a function; it's called and its result used.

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

Colors are `"#rgb"`, `"#rrggbb"` or `"#rrggbbaa"`.

### What a component can use

| Name | What it is |
|---|---|
| `theme.background`, `.foreground`, `.accent`, `.highlight`, `.muted`, `.selection_background`, `.selection_foreground`, `.border_active`, `.border_inactive`, `.urgent` | The palette, as colors |
| `theme.font`, `theme.font_size`, `theme.icon_font` | `monospace`, 14, `Symbols Nerd Font Mono` |
| `caliv.alpha(color, a)` | The color with its alpha multiplied by `a` |
| `caliv.mix(a, b, t)` | Between two colors: `t` = 0 is `a`, 1 is `b` |
| `caliv.log(...)`, `print(...)` | A line on stderr with the file and line |
| `caliv.version` | `"0.1.0"` |

Lua's standard libraries are all there (`os.date`, `string`, `io`, …). Each
component runs in its own Lua state, so one can't reach another's globals.

## How it draws

One EGL context (OpenGL ES 3 when there is one, else 2) draws every surface.
Each widget is one quad through one shader: a rounded rectangle as a signed
distance, with its border, gradient and antialiased edge, or a texture for
text and images. Text is rendered by desk's fonts (with fontconfig's
fallback, so Nerd Font icons and other scripts work) into a texture per
string, at the output's scale; images are decoded by desk and mipmapped.
Surfaces follow fractional scale through the viewporter. Frames are paced by
frame callbacks, and nothing is drawn while nothing changes.

Not in 0.1, and when they come:

- Live values, timers and animation: 0.2. A component's Lua state is closed
  once it has loaded.
- Pointer input: 0.3. Clicks on caliv's surfaces go nowhere yet.
- The whole surface is redrawn on a change; damage tracking comes with
  animation (0.2), when frames are frequent enough for it to matter.
- `clip` cuts to the rectangle, not the rounded corners; `opacity` applies to
  each widget, so overlapping children of a faded parent show through each
  other. Both are layers drawn offscreen, with animation.
- An image's EXIF orientation isn't applied yet.

## Checks on dwl

Automated, in a headless dwl and offscreen (2026-12-03): the shipped bar
draws as designed; errors are reported with the file, line and widget for a
syntax error, an unknown property, a bad color, a plain table, a wrong root,
an endless loop and a 512 MiB allocation; saving resizes the bar in place,
a broken file brings up the error panel at the top right and fixing it takes
it away, removing a file closes its surface; starting with a broken file
shows the saved copy; clean under ASan and UBSan with two outputs.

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
