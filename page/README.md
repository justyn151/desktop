# page

`page` is a document viewer for dwl. Version 0.2 opens one PDF as a continuous scroll of pages and zooms. What's left is in [docs/page-roadmap.md](../docs/page-roadmap.md).

It's a normal xdg-shell window with app ID `page`, so dwl tiles or floats it like any other client. Pages are parsed and rendered by [MuPDF](https://mupdf.com/) (libmupdf) on a thread of their own, so a heavy page never holds up scrolling. page draws them at the output's physical resolution through `wp-viewporter` and `wp-fractional-scale-v1`, so text stays sharp at fractional scales, and uses `cursor-shape-v1` for the drag cursor. It's built on [desk](../desk/README.md): the window, keyboard, font (for the page counter), shm buffers and key repeat.

The project was first called `read`, which is a shell builtin, so it was renamed after 0.1.

## Build

On Arch Linux the build needs `gcc`, `make`, `pkgconf`, `wayland`, `wayland-protocols`, `libxkbcommon`, `freetype2`, `fontconfig` and `libmupdf`.

```sh
make
make install      # /usr/local/bin/page; honors PREFIX, BINDIR and DESTDIR
```

## Usage

```text
page [-p PAGE] FILE
```

| Option | Meaning |
|---|---|
| `-p`, `--page PAGE` | Open at the top of page PAGE, counting from 1. A page past the end opens the last one |
| `-h`, `--help` | Show help |
| `-v`, `--version` | Show the version |

`FILE` `-` reads the document from standard input (`curl -s URL | page -`), and page refuses when standard input is a terminal. MuPDF detects the type by content; page is meant for PDFs in this version, though the other formats MuPDF knows (XPS, EPUB, CBZ and others) open too, laid out at MuPDF's default size.

The pages are stacked top to bottom with a small gap, and the window scrolls through them as one long sheet. They open fitted to the window's width; the width used is the most common page size in the document, so one odd page (a fold-out) doesn't change the zoom. A page wider than the window scrolls sideways. Resizing keeps the place. The window title is `name — page N of M — zoom`, where N is the page at the window's middle. A page counter (`12 / 340`) shows in the bottom-right corner while the view moves and fades out a second after it stops.

| Input | Action |
|---|---|
| Down, Up, `j`, `k` | Scroll |
| Wheel, touchpad | Scroll; sideways with Shift or a sideways swipe |
| Middle-button drag | Move the document with the pointer |
| Space, Shift+Space | Down or up a screen, keeping a tenth of it |
| Page Down, Page Up | To the top of the next page; to the top of this page, or the previous one when already there |
| Right, Left | Like Page Down and Page Up, or sideways when the document is wider than the window |
| `l`, `h` | Sideways |
| Home, End | Start, end of the document |
| `+` or `=`, `-` | Zoom in or out, three steps to a doubling, around the pointer (the window's centre when the pointer is elsewhere) |
| Ctrl+wheel, Ctrl+touchpad | Zoom around the pointer |
| `w`, `z` | Fit the width, fit the whole page |
| `0` | 100%: a page at its printed size on a 96 dpi screen |
| Mouse side buttons | Next, previous page |
| `q`, Escape | Close |

Held keys repeat at the compositor's rate. Zoom goes from 10% (less if fitting a page needs it) to 3200%, and the fit modes follow the window's size until the zoom is changed by hand.

Rendering happens on a worker thread, in tiles of at most 1024×1024 pixels, so even 3200% only renders what's on screen. Visible tiles come first, then a screen ahead and a screen behind. While new tiles are on their way, a page shows white, or its tiles from the previous zoom scaled up or down. A tile the view has left behind is abandoned mid-render. Rendered tiles are kept up to 256 MiB (and 1024 tiles), dropping the ones drawn least recently; the worker also keeps the display lists of the last 16 pages, so zooming doesn't parse a page again.

A page that can't be loaded or rendered is drawn as a grey box, with its error in the title when it's the current page; the other pages can still be read.

MuPDF's warnings about damaged files are printed to standard error as `page: warning: ...`. Encrypted documents that need a password aren't supported yet and are refused.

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
