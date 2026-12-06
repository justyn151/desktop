# note roadmap

Implementation plan for `note` (working name), the note-taking app, and the markup language its notes are written in (project 27 in [PLAN.md](../PLAN.md#note-idea-not-scheduled)). Written 2026-12-06 from PLAN's note of 2026-11-28: an app taking after Obsidian (plain-text notes in a folder, linked to each other) and Excalidraw (drawing that looks hand-drawn), on a language of its own that is Markdown-like for writing and LaTeX-like for mathematics and mathematical diagrams, rendered by the app itself because a TeX install is too big to depend on.

There are two projects here, and the language comes first: it's a file format meant to outlast the app, so it's designed, written down and parsed before there's a window to edit it in.

## Starting point (2026-12-06)

- mark (1.0 checks pending) has a CommonMark parser in C, `mark/mark.c`, with an HTML renderer (`mark --html`, which page uses for markdown). It's the start of the text half.
- callia 0.9 makes app windows in Lua, with the virtualised `Scroll`, popups and the keyboard. It has one-line text fields; multi-line editing, which the editor needs, is listed under callia 2.0 and not built.
- desk has fonts through FreeType and fontconfig, and Libertinus Serif is the system's serif face. Libertinus Math, its companion, is an OpenType math font.
- Nothing draws vector paths on the GPU beyond callia's rounded rectangles and arcs.

## Decisions

- **One plain-text file per note, in a folder** (a vault, `~/Notes` by default), with any folders inside it. The app keeps nothing that can't be rebuilt from the files: its index of links, tags and search lives in `$XDG_CACHE_HOME/note/` and is thrown away freely.
- **Drawings live in the note's own file**, as a text block (below), so a note is one file to copy, diff and sync. A big drawing makes a long block; that's the cost, and the point encoding keeps it down.
- **A callia app** (settles PLAN's GUI-or-terminal question): `callia app note`, its windows in Lua, using callia 0.10's title bar for tabs and search. The parser, the math layout, the diagram layout and the hand-drawn strokes are C, as desk modules (`-DDESK_NOTE`), so mark can show notes in the terminal and page can render them, the way both handle markdown now.
- **Our own math layout, from TeX's rules, not TeX.** The algorithm in Appendix G of the TeXbook, for the subset that matters in notes, with its spacing and sizes read from an OpenType math font's `MATH` table (the way modern TeX engines and browsers do it). Libertinus Math by default, to match the serif text; any OpenType math font in its place.
- **Compatible where it costs nothing.** CommonMark's text syntax, `[[wiki links]]` as Obsidian writes them, TeX's math commands by their TeX names. A note that uses only that half opens fine in Obsidian or any Markdown editor; one with drawings shows them as code blocks there.

## The language

Working name for the language and its extension: `.note`, settled when the app is named (an open question below). The spec is its own document, `docs/note-language.md`, written in 0.1; this is its outline.

**Text: CommonMark, plus:**

- `[[Other note]]`, `[[Other note#Heading]]`, `[[Other note|shown text]]`, and `![[Other note]]` to embed one.
- `#tags` in text; front matter between `---` lines at the top, `key: value` only (not full YAML): `tags`, `aliases`, `created`.
- `==highlight==`, `~~strike~~`, task items `- [ ]` and `- [x]`, tables, footnotes `[^1]`.
- Callouts: `> [!note]`, `> [!warning]`, folded with `-`.

**Math:**

- Inline `$a^2 + b^2 = c^2$`, display `$$ … $$` on lines of their own, numbered with `\tag{}` or `\label{}` and referred to with `\eqref{}`.
- Commands by their TeX names: fractions, roots, sub- and superscripts, big operators with limits (`\sum`, `\int`, `\prod`, `\lim`), `\left … \right` and the sized delimiters, accents (`\hat`, `\bar`, `\vec`, `\dot`), the Greek letters, the AMS symbols, fonts (`\mathbb`, `\mathcal`, `\mathfrak`, `\mathrm`, `\mathbf`, `\operatorname`), `\text{}`, the spacing commands.
- Environments: `matrix` and its bracketed kinds, `cases`, `aligned`, `gathered`, `array`.
- Macros: `\newcommand` in a note's front matter or a `macros.note` at the vault's root, with arguments; no `\def`, no catcodes, no TeX programming.

**Diagrams**, in a fenced block, a small language after TikZ for what notes need:

````text
```diagram
axes x=-2..2 y=-1..4 grid
plot y = x^2 from -2 to 2 label "$y=x^2$"
point (1,1) label "$P$" right
line (0,0) -> (1,1) dashed
circle (0,0) r=1
```
````

- Points, lines, arrows, polylines, circles, arcs, rectangles, polygons, filled or not; labels in math, placed by side.
- `axes` and `grid`; `plot` of an expression in `x` (or parametric in `t`) evaluated by a small expression parser in C.
- `cd`: commutative diagrams on a grid, objects and labelled arrows between cells (`A ->[f] B`), as tikz-cd draws them.
- Coordinates, simple arithmetic and named points; no loops or macros in diagrams for now.

**Drawings**, also a fenced block, which the app writes and nobody types:

````text
```drawing id=k3f9 w=640 h=360 seed=1729
s pen=1.5 c=fg 120,80,0.6 +3,+1,0.62 +4,+2,0.65 …
rect 300,40 160x90 rough=1 fill=accent/20
arrow 220,140 -> 300,90 rough=1
text 310,60 "$\nabla \cdot E = \rho/\varepsilon_0$"
```
````

- Strokes (`s`) as points with pressure, delta-encoded, at a quarter pixel; shapes (`rect`, `ellipse`, `line`, `arrow`, `diamond`) stored as shapes, not strokes, so they stay editable; text and math labels.
- Colours by palette role (`fg`, `accent`, `urgent`, with an alpha), so a drawing follows the wallpaper like everything else; plain hex allowed.
- The hand-drawn look is made at render time from the shape and the drawing's `seed`, the way Excalidraw's rough.js does it (jittered double strokes, hachure fills), so it's the same every time it's drawn and the file holds only the clean shape.

## 0.1: The language and its parser

- `docs/note-language.md`: the spec above in full, with an example for every construct and what each renders to.
- The parser in C on desk, grown from mark's CommonMark parser: text, links, tags, front matter, callouts; math and diagram and drawing blocks kept as raw spans for now. Output is a tree that every renderer walks.
- `note check FILE` reports syntax errors with line and column; `note html FILE` renders the text half to HTML (math as its source in `<code>`).
- `make check`: the CommonMark spec tests still pass on the text half, and a corpus of notes with the extensions renders to the HTML expected.
- mark shows `.note` files in the terminal through the same parser; page through `note html`, as it does markdown with `mark --html`.

## 0.2: The app, reading and writing

- `apps/note.lua`: the vault as a tree in a sidebar, the note on the right rendered, Ctrl+E to switch the note to its source in an editor, back to rendered on Ctrl+E or leaving it.
- Needs callia's multi-line text field: selection, the clipboard, undo, word moves, scrolling, input of any Unicode. It's built here, for callia, as the first piece of 2.0's text work, and reused by cal's and todo's notes.
- Save on a pause and on leaving; atomic writes through desk; a file changed on disk while open is reloaded if unedited, or asks.
- Tabs in callia 0.10's title bar; new note, rename, move, delete to the trash (desk's `fs` trash, as files does).

## 0.3: Links and the vault

- `[[links]]` followed by click; Ctrl+click opens in a new tab; a link to a note that doesn't exist creates it.
- The index in C: links, backlinks, tags, headings, aliases, kept up to date by a watch on the vault.
- A backlinks pane, a quick switcher (Ctrl+O, fuzzy by title and alias, callia's apps ranking), full-text search (Ctrl+Shift+F) across the vault, the tags as a list.
- Renaming a note rewrites every link to it.
- Embeds (`![[note]]`, `![[image.png]]`) shown in place.

## 0.4: Math

- The `MATH` table read through FreeType (constants, italics corrections, kerning, glyph variants and assemblies for big delimiters and radicals).
- Layout from TeX's rules: atoms by class with TeX's spacing table, the four styles (display, text, script, scriptscript) and their cramped forms, fractions, radicals, sub- and superscripts, big operators with limits, delimiters that grow, accents, matrices and alignments, `\text`.
- Macros.
- Rendered math is drawn by callia as positioned glyphs from the atlas, so it scales with the window and follows the palette; `note html` writes MathML, which browsers draw themselves.
- Inline math is rendered while editing the line next to it; the line with the cursor shows its source.
- `make check`: a set of formulas from real notes, each laid out and compared with LaTeX's output (box sizes within a pixel at 16 px), the comparisons rendered once with a real TeX on the build machine and committed.

## 0.5: Diagrams

- The diagram language parsed and laid out in C: coordinates, shapes, the expression parser for plots, labels in math (0.4's layout), `cd` grids with arrows that avoid their objects.
- Drawn by callia as paths: callia's renderer gets lines, polylines, curves and fills in general, beyond rounded rectangles and arcs (tessellated on the CPU, drawn as triangles).
- Errors point at the line inside the block; the last good drawing stays with the error over it, the way callia shows a component's.

## 0.6: Drawing

- A canvas block in a note: freehand strokes with pressure from a tablet (callia gets `zwp_tablet_v2`; the mouse draws at a fixed pressure), the hand-drawn shapes, arrows that stick to shapes, text and math labels.
- Select, move, resize, rotate, group, delete, undo; the colours from the palette roles; zoom and pan inside the block.
- Stroke smoothing and pressure to width as Excalidraw's perfect-freehand does it, in C.
- A drawing can also be a note of its own (a file that is only a drawing block), opened full-window, for a whiteboard.

## 0.7: Export and polish

- `note html` complete: math as MathML, diagrams and drawings as SVG; a folder of notes to a static site with working links.
- PDF through page's MuPDF (HTML to PDF), so a note prints.
- Daily notes (Ctrl+D opens today's, from a template), templates, and note's settings in Settings.
- Links into cal and todo: `[[cal:2026-12-24]]` and `[[todo:UID]]`, once [todo-cal-roadmap.md](todo-cal-roadmap.md) is in.

## 1.0

- Two weeks as the only notes app, including a course's worth of math.
- Fuzzing the parser, the math layout (deeply nested input, huge matrices), the diagram parser and the drawing block decoder under ASan and UBSan.
- Failure checks: a 10 MB note, a vault of 20,000 notes (the index builds in the background, the window opens at once), a malformed drawing block shown as source with its error, never lost on save.
- The spec frozen at 1.0: later versions only add, and a 1.0 note renders the same forever.
- README, tag `note-1.0.0`.

## Later, not scheduled

- A graph view of the links.
- Sync between machines (Syncthing on the vault works today, with nothing written for it).
- Live preview everywhere (Obsidian's mode, rendered while typing except the line being edited) rather than the switch between rendered and source; 0.4's inline math is the first step.
- Importing an Obsidian vault (mostly as-is) and Excalidraw files (into drawing blocks).
- More of TeX: `\begin{align}` with numbering across lines, `\overbrace`, `\xrightarrow`, chemistry (`\ce`).

## Open questions

- The names: the app, the language and the extension.
- How far TeX goes: is `\newcommand` enough, or are notes going to want TikZ's loops and styles in diagrams?
- Whether a note's drawings should be allowed in a separate file next to it, when a drawing gets very large, at the cost of a note being one file.
- Where the parser lives: in desk (shared by note, mark and page) or in note's own C module with mark linking it.
