# mark

`mark` shows markdown in the terminal. It lays a file out for the terminal's width, with real bold and italic, underlined links you can Ctrl+click in deal, shaded code blocks and box-drawn tables, and shows it in its own pager, where you can follow links between files, search, and jump between headings. It takes its colors from the wallpaper, reloads the file when it's saved, so it works as a live preview beside an editor, and `e` opens the file in your editor at the part you're reading. What's left before 1.0 is in [docs/mark-roadmap.md](../../docs/mark-roadmap.md).

The parser is hand-written and follows CommonMark 0.31.2, passing all 652 of the spec's examples, plus GitHub's tables, strikethrough, task lists and bare-URL autolinks, passing GitHub's 21 examples for them. It's one `mark.c` and one `mark.h`, plus desk's config parser, palette reader and file watch, with nothing beyond the C library.

## Build

On Arch Linux the build needs `gcc` and `make`. `make check` also uses `python3` for the CommonMark examples, when it's installed.

```sh
make
make check        # golden outputs, exit codes, the spec's examples, pathological inputs
make install      # /usr/local/bin/mark and mark.desktop; honors PREFIX, BINDIR, DATADIR and DESTDIR
make default      # make mark the default for text/markdown, with xdg-mime
```

`make install PREFIX=~/.local` installs it next to deal. The desktop entry runs mark in a terminal (`Terminal=true`), so run starts it in deal and file managers open markdown files with it.

## Usage

```text
mark [OPTIONS] [FILE]
```

| Option | Meaning |
|---|---|
| `FILE` | The markdown file. `-`, or no argument, reads standard input when it isn't a terminal |
| `--width N` | Lay out for `N` columns (1 to 1000) |
| `--plain` | No escape sequences at all: no colors, attributes or links. Prints instead of paging |
| `--no-pager` | Print instead of paging, even to a terminal |
| `--html` | Print HTML instead: CommonMark's, with GitHub's extensions. page shows markdown through it |
| `--anchors` | With `--html`, give headings GitHub's ids (`usage`, then `usage-1`), so `#anchor` links work |
| `-h`, `--help` | Show help |
| `-v`, `--version` | Show the version |

Without `--width`, text is as wide as the terminal up to `[layout] width` (80), so long lines stay readable in a wide window. When the output isn't a terminal, the width is `[layout] width`, or 80 when that's 0.

When standard output is a terminal, mark shows the document in its pager (below). Otherwise it prints the document and exits. Printed output keeps its escape sequences (`mark README.md | less -R` works); `--plain` drops them. Setting `NO_COLOR` drops the colors but keeps bold, italic and underlines.

## The pager

The document opens on the terminal's alternate screen, so quitting leaves the shell as it was, and a status line at the bottom shows the file, the heading you're in and how far through you are (`Top`, `End`, `All` or a percentage). Keys are read from the terminal itself, so `cat notes.md | mark` pages too.

| Key | Action |
|---|---|
| `j`, Down, Enter | Down a line (also `e`, Ctrl+N, Ctrl+E) |
| `k`, Up | Up a line (also `y`, Ctrl+P, Ctrl+Y) |
| Space, `f`, PageDown, Ctrl+F | Down a screen |
| `b`, PageUp, Ctrl+B | Up a screen |
| `d`, Ctrl+D / `u`, Ctrl+U | Down / up half a screen |
| `g`, Home, `<` / `G`, End, `>` | Top / bottom |
| `l`, Right / `h`, Left | Scroll tables wider than the screen sideways |
| Tab / Shift+Tab | Focus the next / previous link; the status line shows where it goes |
| Enter | Follow the focused link (with none focused, down a line) |
| Click | Follow the link under the pointer |
| Backspace | Back to where you were before the last link or jump |
| `/`, `?` | Search forward, backward; `n` and `N` repeat it |
| `]`, `[` | Next, previous heading |
| `o` | Outline of the headings: move with `j`/`k`, Enter jumps |
| `e` | Edit the file at the part on screen, then come back |
| Mouse wheel | Three lines per notch; a horizontal wheel scrolls sideways |
| Escape | Clear a focused link or search highlights; with neither, quit |
| `q`, Ctrl+C | Quit |
| `r`, Ctrl+L | Redraw |
| Ctrl+Z | Suspend to the shell (`fg` to come back) |

Following a link to another markdown file (`.md`, `.markdown`) opens it in the pager, at the heading its `#anchor` names; an `#anchor` alone jumps within the document, using GitHub's heading anchors. Other links go to `xdg-open` (from `xdg-utils`), which runs detached; without it, the status line says so and shows the link. Backspace returns through up to 32 places.

Search is plain text over what's on screen, case-insensitive unless the pattern has a capital. Matches are highlighted, the current one in yellow; a phrase broken across two lines isn't found.

Resizing the window reflows the text and keeps the paragraph you were reading at the top. Code blocks wrap; only tables too wide even after their columns shrink run past the right edge, and only they move with `←` and `→`. The pager reports mouse clicks so the wheel works, so in deal select text with Shift held.

## What it draws

| Markdown | Drawn as |
|---|---|
| `# H1` | Bold, accent color, double underline |
| `## H2` | Bold, accent color |
| `### H3` | Bold |
| `####` to `######` | Bold and muted, with the `#` marks kept, dim |
| `*em*`, `**strong**` | Italic, bold (deal draws real faces for both) |
| `` `code` `` | Highlight color on a shaded background |
| `[link](url)` | Underlined in the accent color, as an OSC 8 hyperlink. The URL isn't printed |
| `![alt](src)` | `[image: alt]` in muted italics, linked to the image |
| `> quote` | A muted `│` bar per level, text in italics |
| Lists | `•` `◦` `▪` by depth; ordered lists keep their numbers, right-aligned |
| Code blocks | A shaded band the width of the text, with two columns of padding on each side and a shaded row above and below. Long lines wrap at the last space (or at the cell) and continue under their indentation. Tabs expand to 4 columns |
| `---` | A muted rule across the text width |
| Tables | Box drawn in a muted color, header bold, columns aligned as the delimiter row says (`:--`, `:-:`, `--:`) |
| `~~struck~~` | Strikethrough (one or two tildes) |
| `- [ ]`, `- [x]` | `☐` or `☑` in place of the bullet; done items muted and struck through |
| `www.example.com`, `https://…`, `me@example.com` | Links, without angle brackets, as on GitHub |
| HTML | Shown as written, muted. It isn't rendered |

Text wraps at spaces; a word longer than the line breaks where it must. Widths come from `wcwidth`, the same as deal, so wide characters (CJK, emoji) and combining accents line up.

Colors are described under [Colors](#colors) below.

Relative links point at the file next to the document (`file://host/path`), and `#anchor` links point into the document itself. Read from standard input, relative links aren't linked. deal opens only HTTP and HTTPS links on Ctrl+click.

Control characters in the file, such as an escape character, are shown as `�`, so a file can't send escape sequences to the terminal. Invalid UTF-8 shows as `�` as well.

Files up to 64 MiB open. Container blocks (quotes and lists) nest up to 32 levels; anything deeper reads as text.

A table gets each column's natural width when it fits. When it doesn't, each column gets at least its longest word and the rest of the room goes to the columns with the most text, whose cells wrap (if even the words don't fit, the widest columns shrink together, none below 6 columns); if any row then wraps, a rule separates every row. A table that still doesn't fit, with many columns, scrolls sideways in the pager and is cut with `…` when printed.

Only the most common named entities are known (`&copy;`, `&mdash;`, `&nbsp;` and about eighty more); numeric references (`&#169;`) always work, and an unknown name stays as written.

## Exit status

| Status | Meaning |
|---|---|
| 0 | The document was shown |
| 1 | The file couldn't be read, or was larger than 64 MiB |
| 2 | Usage error, or standard input is a terminal |

## Configuration

mark reads `~/.config/mark/mark.conf` (or `$XDG_CONFIG_HOME/mark/mark.conf`), and writes the commented sample, [mark.conf](mark.conf), there the first time it runs. The command line wins over it. A mistake is reported with its line number, on standard error and on the pager's status line, and that setting keeps its default. Comments go on lines of their own.

| Setting | Default | Meaning |
|---|---|---|
| `[layout] width` | `80` | The widest the text gets; `0` follows the terminal |
| `[layout] margin` | `2` | Blank columns left of the text in the pager. It shrinks on narrow terminals |
| `[colors] source` | `palette` | `palette` for wall's colors in RGB, `ansi` for the terminal's 16 colors |
| `[pager] enable` | `true` | `false` prints, like `--no-pager` |
| `[pager] mouse` | `true` | Wheel and click reports. With them on, hold Shift to select text in deal |
| `[pager] wheel_lines` | `3` | Lines per wheel notch |
| `[links] open` | `xdg-open` | The command for links that aren't markdown. It runs through `sh`, so it can have arguments; the URL comes last |

## Colors

With `source = palette`, colors come from the palette wall writes for the wallpaper (`~/.cache/wall/colors.conf`): `accent` for headings, bullets and link underlines, `highlight` for code, `muted` for quotes, rules and the dim parts of headings, `border_inactive` for tables, the selection colors for search matches and the focused link, and a shade a little toward the foreground from the background behind code. Text without a color of its own stays in the terminal's foreground. The pager watches the palette, so a new wallpaper recolors an open document.

With `source = ansi`, or when there's no palette, the same roles use the terminal's colors: blue (4), yellow (3), bright black (8), and black (0) behind code. deal derives all sixteen from the wallpaper too, so they also follow it, more loosely. `NO_COLOR` turns colors off either way.

## Live preview and editing

The pager watches the open file. When it's saved, whether replaced or written in place, mark reads it again and keeps the line at the top of the screen where it was, even when text was added or removed above it. Open the file in lead in one tile and mark in the next to see it as you write.

`e` opens the file in `$VISUAL`, `$EDITOR` or `editor` (lead), at the source line of the block at the top of the screen (`editor +N file`), and returns to the same place when the editor exits. Ctrl+C in the editor doesn't quit mark.

## Tests

`make check` runs `tests/run.sh`:

- Each `tests/NAME.md` must render to `NAME.txt` with `--plain`, and to `NAME.ansi` with escapes. A name ending in `-N` renders at width `N`.
- Exit codes, standard input, line endings, invalid UTF-8 and `NO_COLOR`.
- The config: written on first run and read back without complaints; `[layout] width` and `--width` over it; typos reported with their line. The palette's colors on headings, code and tables, and none with `source = ansi` or `NO_COLOR`. The tests use a config and cache directory of their own, so yours doesn't change the results.
- `tests/commonmark.py` runs the CommonMark 0.31.2 examples (`tests/spec.json`) through a test build with an extra `--commonmark` option (no extensions) through `--html` and compares the HTML, does the same for GitHub's examples of the extensions (`tests/gfm.json`, from cmark-gfm's `test/spec.txt`), then times inputs that make naive parsers quadratic (thousands of unclosed brackets, emphasis or comments, deep nesting, one very long line, huge tables). Each must finish within two seconds.

## Manual checks (0.5)

Checked offline in a pty: the margin; reloading on a replaced file and an in-place write, keeping the top line when a paragraph is added above; `e` with a stand-in editor (`+5 file`), coming back at the same place with its change shown, and Ctrl+C in the editor leaving mark running; a palette change recoloring the screen; a configured opener with arguments and a missing one; a config typo on the status line; `mouse = false`. Under ASan and UBSan too. lead opens at `+N`, past the end at the last line.

- [ ] Changing the wallpaper recolors an open mark within a second.
- [ ] Saving the file in lead in another tile updates mark without losing your place.
- [ ] `e` opens lead at the right line and comes back to the same place.
- [ ] After `make install PREFIX=~/.local`, run lists mark; `make default` makes markdown files open in it.
- [ ] A typo in `mark.conf` shows its line on the status line and the rest still works.

## Manual checks (0.4)

Checked offline in a pty: following links across files and anchors and coming back, missing files and a missing opener, search and its highlights, heading jumps, the outline and clicks, and the back stack's limit, plus random input under ASan and UBSan.

- [ ] `mark PLAN.md`: Tab to `docs/view-roadmap.md` and Enter opens it; Backspace returns to the same spot. A link to an `#anchor` jumps.
- [ ] `/foot` finds every match, `n` wraps with a message, Escape clears the highlights.
- [ ] `]` steps through headings; `o` lists them, and Enter and clicks jump.
- [ ] With `xdg-utils` installed, an `https://` link opens in the browser and mark keeps running.

## Manual checks (0.3)

Checked offline in a pty: quitting by every key and signal leaves the main screen and terminal modes as they were; arrows, PageDown, Home/End and the wheel; resize keeps the top paragraph; a wide table scrolls sideways to its edge; piped input pages; tiny sizes and random input under ASan and UBSan.

- [ ] In deal, hold `j` in `mark docs/deal-roadmap.md`: smooth, never a half-drawn frame.
- [ ] Resize the window (tile ↔ float): the text reflows and the same paragraph stays at the top.
- [ ] `q`, Ctrl+C and `kill` from another terminal all leave the prompt as it was.
- [ ] The wheel scrolls; Shift+drag selects text.
- [ ] Ctrl+Z drops to the shell with the screen restored; `fg` brings the pager back.
- [ ] `mark file | less -R` and `mark --no-pager file` still print.

## Manual checks (0.2)

Checked offline: GitHub's examples and the golden tests; every README and roadmap here renders at widths 30 and 80, and 4,000 mutated documents with tables, task lists and autolinks parse and render, all under ASan and UBSan.

- [ ] In deal, `mark PLAN.md` shows its tables boxed and aligned, and the roadmaps' wide tables wrap inside their cells with rules between rows.
- [ ] Struck text and done tasks show strikethrough; bare `https://` links open with Ctrl+click.

## Manual checks (0.1)

Checked offline: every README and roadmap in this repository renders without errors at widths 37 and 80; the spec examples render at widths 1, 7 and 30, and 3,000 randomly mutated documents parse and render, all under ASan and UBSan.

- [ ] In deal, `mark README.md` for each README here: headings stand out, code is shaded, links are underlined in the accent color, and Ctrl+click opens an HTTP link.
- [ ] `mark README.md | cat` and `mark --plain README.md` show the same text, with and without escapes (apart from the spaces that fill shaded code lines).
- [ ] `mark --width 40 docs/view-roadmap.md` wraps everything at 40 columns.
- [ ] A file of emoji and Japanese text wraps at the right column in deal.
