# page

`page` is a document viewer for dwl. Version 0.6 opens PDF, EPUB, Word (.docx), OpenDocument (.odt) and markdown (through mark) as a continuous scroll of pages, zooms, navigates (an outline sidebar, go to page, links, back and forward), searches, selects and copies text, asks for passwords, reloads when the file changes, has a dark reading mode, reopens each file where it was left, and takes its colors from the wallpaper. Settings are in `~/.config/page/page.conf`. It's the default for markdown and the other formats after `make default`. What's left is in [docs/page-roadmap.md](../../docs/page-roadmap.md).

It's a normal xdg-shell window with app ID `page`. The integrated dwl has a rule for it: it opens floating and centred, over whatever has focus (over the files window when opened from files). Pages are parsed and rendered by [MuPDF](https://mupdf.com/) (libmupdf) on a thread of their own, so a heavy page never holds up scrolling. page draws them at the output's physical resolution through `wp-viewporter` and `wp-fractional-scale-v1`, so text stays sharp at fractional scales, and uses `cursor-shape-v1` for its cursors. It's built on [desk](../../desk/README.md): the window, keyboard, font (for the page counter, the outline and the go-to field), the text field's editing, detached launching (for links), the clipboard, shm buffers and key repeat.

The project was first called `read`, which is a shell builtin, so it was renamed after 0.1.

## Build

On Arch Linux the build needs `gcc`, `make`, `pkgconf`, `wayland`, `wayland-protocols` (including primary-selection), `libxkbcommon`, `freetype2`, `fontconfig` and `libmupdf`.

```sh
make
make install      # /usr/local/bin/page and page.desktop; honors PREFIX, BINDIR, DATADIR and DESTDIR
make default      # page opens PDF, EPUB, DOCX, ODT and markdown files, through mimeapps.list
```

Markdown needs [mark](../mark/README.md) on the `PATH`. `make default` takes markdown over from mark, which stays the terminal viewer; mark's own `make default` takes it back.

## Usage

```text
page [-p PAGE] FILE
```

| Option | Meaning |
|---|---|
| `-p`, `--page PAGE` | Open at the top of page PAGE, counting from 1, over the remembered place. A page past the end opens the last one |
| `-h`, `--help` | Show help |
| `-v`, `--version` | Show the version |

`FILE` `-` reads the document from standard input (`curl -s URL | page -`), and page refuses when standard input is a terminal. MuPDF detects the type by content, so standard input takes PDF and EPUB but not markdown.

## Formats

| Format | How |
|---|---|
| PDF | Pages as printed |
| EPUB, Word (`.docx`), OpenDocument text (`.odt`) | MuPDF lays them out into pages 500 points wide and 700 tall, about 75 characters of 12-point text a line. ODT is recognized by its extension |
| Markdown (`.md`, `.markdown`, `.mdown`, `.mkd`, `.mkdn`) | `mark --html --anchors` turns it into HTML, which MuPDF lays out with page's stylesheet as one continuous sheet |

Laid-out documents open at the reading fit: the window's width, but no more than 100%, so a wide window doesn't make the text huge. `w` still fits the full width, and zoom works as for a PDF. MuPDF lays them out once at the fixed width, so resizing zooms rather than rewrapping, and the place stays put.

Markdown is laid out in 700-point pages, the way MuPDF works, but they're drawn joined with no gap, and the page counter and page numbers in the title are left out. The sheet ends a little below the last line. Headings become the outline. Images load relative to the file. Links to `#anchors` jump (GitHub's ids, as mark's pager uses), web links open in the browser, and links to another document page shows (markdown, PDF, EPUB, DOCX, ODT) open it in the same window, Back returning (Ctrl+click opens a new window instead); other files only get a note. A markdown file that mark can't read, or a missing mark, says why and exits 1.

Other formats MuPDF knows (XPS, MOBI, FB2, CBZ and others) may open by content, but aren't registered or tested.

The pages are stacked top to bottom with a small gap, and the window scrolls through them as one long sheet. They open fitted to the window's width; the width used is the most common page size in the document, so one odd page (a fold-out) doesn't change the zoom. A page wider than the window scrolls sideways. Resizing keeps the place. The window title is `name — page N of M — zoom`, where N is the page at the window's middle, or `name — page iv (4 of M) — zoom` when the document labels its pages. A page counter (`12 / 340`, or `iv (4 / 340)`) shows in the bottom-right corner while the view moves and fades out a second after it stops.

| Input | Action |
|---|---|
| Down, Up, `j`, `k` | Scroll |
| Wheel, touchpad | Scroll; sideways with Shift or a sideways swipe |
| Middle-button drag | Move the document with the pointer |
| Space, Shift+Space | Down or up a screen, keeping a tenth of it |
| Page Down, Page Up | To the top of the next page; to the top of this page, or the previous one when already there |
| Right, Left | Like Page Down and Page Up, or sideways when the document is wider than the window |
| `l`, `h` | Sideways |
| Home, End | Start, end of the document (Back returns) |
| `+` or `=`, `-` | Zoom in or out, three steps to a doubling, around the pointer (the window's centre when the pointer is elsewhere) |
| Ctrl+wheel, Ctrl+touchpad | Zoom around the pointer |
| `w`, `z` | Fit the width, fit the whole page |
| `i` | Dark reading on or off |
| `0` | 100%: a page at its printed size on a 96 dpi screen |
| F9, `o` | Show or hide the outline |
| `g`, Ctrl+G | Go to a page, by label or number |
| Alt+Left, Alt+Right | Back, forward across jumps, and across files a link opened |
| Backspace, mouse side buttons | Back; the forward side button goes forward |
| Click a link | Follow it; a link to another document opens it in the window |
| Ctrl+click a link | Open a linked document in a new window |
| `/`, Ctrl+F | Find |
| `n`, `N` | Next, previous match |
| Drag, double-click, triple-click | Select text, a word, a line |
| Ctrl+C | Copy the selection |
| `q` | Close |
| Escape | Close the field; else clear the selection; else clear the search; else close |

Held keys repeat at the compositor's rate. Zoom goes from 10% (less if fitting a page needs it) to 3200%, and the fit modes follow the window's size until the zoom is changed by hand.

Rendering happens on a worker thread, in tiles of at most 1024×1024 pixels, so even 3200% only renders what's on screen. Visible tiles come first, then a screen ahead and a screen behind. While new tiles are on their way, a page shows white, or its tiles from the previous zoom scaled up or down. A tile the view has left behind is abandoned mid-render. Rendered tiles are kept up to 256 MiB (and 1024 tiles), dropping the ones drawn least recently; the worker also keeps the display lists of the last 16 pages, so zooming doesn't parse a page again.

## Outline, links and history

F9 or `o` shows the document's outline (its table of contents) in a sidebar on the left, with each entry's page label on the right. Clicking an entry goes there; clicking its arrow, or an entry that goes nowhere, folds or unfolds its children. Entries start folded as the document says, and a lone top entry starts open. The section being read (the entry starting last above a quarter of the way down the view) is highlighted, and the sidebar scrolls to keep it in sight. The wheel scrolls the sidebar when the pointer is over it, and its edge can be dragged, from 120 logical pixels to half the window. A document without an outline shows "No outline".

`g` or Ctrl+G opens a field at the top with the current page's label selected. It takes a page label (`iv`, `A-3`, any case) or a number; a label wins, so `5` is the page printed 5. Enter goes there; a page that doesn't exist turns the text red and leaves the field open, and Escape closes it.

Links come with a page's first render, so they work as soon as it's on screen. Over a link the pointer becomes a hand and the bottom-left corner shows where it goes: a URL, or `Page 12`. Clicking a link inside the document jumps to its destination, just below the window's top. A link outside it opens with `xdg-open`, detached, when it's `http:`, `https:` or `mailto:`; others (`file:` and the like) only show a note, since they could start anything.

Jumps (links, the outline, the go-to field, Home and End) are remembered, up to 64 back and forward. Back and forward return to the same spot on the page, at the current zoom.

A link to another document (markdown, PDF, EPUB, DOCX, ODT) opens it in the same window, at the link's `#anchor` when it has one. The file is one more stop in the history: Alt+Left or Backspace goes back to the one before at the place you left it, and Alt+Right forward again. Each file keeps its own fit and zoom, and its password once given; the window watches whichever file it shows. Ctrl+click opens the link in a new window. A locked document opens in a window of its own, which asks for the password; so does any link when the first document came from standard input.

## Search, selection and copying

`/` or Ctrl+F opens a field at the top with the last search selected. The search runs as you type (ignoring case) on the rendering thread, a page at a time whenever no page is waiting to be drawn, starting at the view's top and wrapping round. Matches are highlighted in amber as they're found, the current one in orange, and the first one after where you were is shown; Back returns there. The field counts them (`3 of 41`, with `…` while searching, or `no matches`). Enter or `n` goes to the next match and Shift+Enter or `N` to the previous, scrolling it a third of the way down the view when it's out of sight; with the field closed, a note counts them. Escape closes the field and keeps the highlights; another Escape clears them.

Over a page the pointer is a text cursor. Dragging selects text in reading order, so in a two-column paper a selection from the bottom of the left column to the top of the right takes in nothing else; a double click selects a word and a triple click a line, and dragging after them goes by words or lines. The selection can span pages, and the wheel scrolls during a drag. A click without a drag clears it. Ctrl+C copies it to the clipboard, which a note confirms (`Copied 214 characters`), and releasing the button makes it the primary selection, for a middle click elsewhere. As with any Wayland client, page serves what it copied itself, so it can only be pasted while page is open; keeping it after page closes waits for `clip`, the planned clipboard manager. The copying happens on the rendering thread, which reads each page's text, so a selection over hundreds of pages copies whole.

A page's text is extracted when it comes on screen (when 16 or fewer pages are), and the last 32 pages' are kept for selecting. Scanned pages have no text until OCR comes.

A page that can't be loaded or rendered is drawn as a grey box, with its error in the title when it's the current page; the other pages can still be read.

MuPDF's warnings about damaged files are printed to standard error as `page: warning: ...`.

## Passwords, reloading and dark reading

A PDF locked with a password opens a window with a Password field, shown as dots. Enter tries it; a wrong one says so and stays selected for another try, and Escape closes the window. A PDF that only has an owner password (one that restricts printing and the like) opens straight away.

page watches the file and reloads it 150 ms after it changes, whether it's rewritten in place (LaTeX) or replaced (Typst, editors that save atomically). The new version is opened beside the old one and swapped in only when it opens: the view stays at the same place on the same page, at the same zoom, the search runs again without moving the view, and back and forward keep their places (on the last page when they pointed past the new end). A PDF that doesn't end with `%%EOF`, or that MuPDF has to repair when the old one didn't need it, is taken for one caught mid-write and skipped until the next write (MuPDF 1.28.6's repair of some cut-off PDFs crashes, so they aren't even tried); so is a file that's gone or won't open, with a note in the corner, and the old one stays. A locked PDF reloads with the password it was opened with. For markdown, mark runs again, so page is a live preview beside an editor. Standard input isn't watched.

`i` turns dark reading on: each page's brightness is mapped from black to the palette's foreground and from white to its background (wall's `colors.conf`; a dark grey and light grey without one), and each pixel keeps its difference from grey, so colors keep their hue: red stays red and blue links stay blue, only lighter. Photos get the same mapping, so they look like negatives in brightness but not in color. The pages are rendered again for it, from the worker's cached display lists. `[view] dark` in the config turns it on at start, or makes it follow the wallpaper (on while the palette's background is dark).

## Configuration

page reads `~/.config/page/page.conf` (or under `$XDG_CONFIG_HOME`) when it starts, and writes the commented default there the first time. A key that's unknown or a value that doesn't parse is reported on standard error and in the window's corner, and the default stays.

| Key | Default | Meaning |
|---|---|---|
| `[view] zoom` | `fit-width` | How PDFs open: `fit-width`, `fit-page` or a percent (`125`). Books, Word files and markdown fit the width up to 100% |
| `[view] page_gap` | `8` | Logical pixels between and around pages, 0 to 100 |
| `[view] dark` | `off` | Dark reading at start: `off`, `on`, or `follow` the wallpaper |
| `[colors] source` | `palette` | `palette` takes the interface's and dark reading's colors from wall's palette, following the wallpaper live; `builtin` keeps page's greys |
| `[colors] background` | `auto` | Around the pages: `auto` or `#RRGGBB` |
| `[outline] show` | `false` | Open with the outline shown, when the document has one |
| `[outline] width` | `260` | The outline's width at first, in logical pixels |
| `[places] remember` | `true` | Reopen files where they were left |
| `[render] cache_mb` | `256` | Megabytes of rendered pages kept, 16 to 16384; those on screen always stay |

With the palette, the outline, the fields and the notes take wall's background, foreground, muted, accent, border and selection colors, and dark reading its background and foreground. When wall writes a new palette, an open window changes with it; with `dark = follow` it also turns dark reading on or off. A light palette's background is darkened a little around the pages, so white pages keep their edges.

### Remembered places

When a window closes, and when a link takes it to another file, page writes where the file was left to `~/.local/state/page/places` (or under `$XDG_STATE_HOME`): the page, the spot on it, the fit and the zoom, keyed by the file's real path. The next time the file opens it opens there. A file that changed since (its size or modification time) opens at the top of the same page, and the first page when it has fewer pages now. `-p` wins over it. The newest 1000 files are kept; several windows closing at once merge their places rather than overwrite each other's. Standard input isn't remembered.

## Exit status

| Status | Meaning |
|---|---|
| 0 | The window was closed |
| 1 | The document couldn't be opened, or the Wayland connection failed |
| 2 | Usage error |

## Manual verification on dwl

0.1:

- [x] A PDF opens, turns pages and closes (confirmed on dwl)
- [ ] A text PDF, a scanned PDF and a large one (500+ pages) open; text is sharp at 1× and at a fractional scale
- [ ] A damaged or non-PDF file says why and exits 1
- [ ] `-p 40` opens on page 40; `-p 9999` opens the last page
- [ ] `cat paper.pdf | page -` works

0.2:

- [x] Scrolls and zooms on dwl (confirmed)
- [ ] Holding `j` through a 500-page document stays smooth, and memory stays bounded (watch `RES` in `top`)
- [ ] Ctrl+wheel and Ctrl+touchpad keep the point under the pointer still
- [ ] A heavy page (a big scanned map, a dense vector drawing) never holds up scrolling; scrolling past it shows the next pages at once
- [ ] Zooming shows the old zoom scaled, then turns sharp
- [ ] `w`, `z` and `0`; resizing in fit width or fit page refits, and keeps the place
- [ ] Middle-button drag, Shift+wheel and `h`/`l` move sideways when zoomed in
- [ ] The page counter appears while scrolling and fades about a second after

0.3:

- [x] A book with a deep outline: F9 shows it, clicking entries jumps there, arrows fold, the highlighted section follows scrolling (outline and go to page confirmed on dwl)
- [ ] Dragging the sidebar's edge resizes it, and fit width refits the pages
- [x] `g`, a label (`iv`) or number, Enter; a page that doesn't exist turns red
- [ ] A paper's citation links jump, and Alt+Left, Backspace or the back side button returns to the same spot
- [ ] The pointer becomes a hand over links, and a web link opens in the browser

0.5:

- [ ] A locked PDF asks for its password, refuses a wrong one, opens with the right one
- [ ] Recompiling a LaTeX paper while it's open reloads it on the same page; saving a markdown file in lead updates page beside it
- [ ] `i` on a paper and on a page with photos: text in the palette's colors, figures still readable

- [ ] A real EPUB book: chapters in the outline, text sharp, search and copy work
- [ ] A DOCX from Word or Google Docs, and an ODT from LibreOffice, open with their tables and images
- [ ] A README with images, tables and code opens from files with a double click after `make default`, floating over files; links to other markdown files open them in the same window and Alt+Left returns, Ctrl+click opens a new window, `#anchor` links jump
- [ ] A long markdown file (a spec) scrolls smoothly with no visible seams between its pages

0.4:

- [ ] Searching a 500-page book for a common word stays responsive, the count climbs, and `n`/`N` step through
- [ ] A two-column paper copies in reading order, not across columns
- [ ] Double-click and triple-click select a word and a line
- [ ] Copied text pastes into deal, lead and Helium with Ctrl+V, and the selection with a middle click

0.6:

- [ ] Reopening a book returns to the last page, at the same zoom; `-p 1` still opens page 1
- [ ] Changing the wallpaper in wall recolors the outline and the fields of an open window; with `dark = follow`, a light wallpaper turns dark reading off
- [ ] A mistake in `page.conf` shows in the window's corner
- [ ] Double-clicking a PDF in files opens page floating over files
- [ ] A PDF downloaded in Helium opens in page from the downloads list
