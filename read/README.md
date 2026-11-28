# read

`read` is a document viewer for dwl. Version 0.1 opens one PDF, fits the page's width to the window and turns pages. What's left is in [docs/read-roadmap.md](../docs/read-roadmap.md).

It's a normal xdg-shell window with app ID `read`, so dwl tiles or floats it like any other client. Pages are parsed and rendered by [MuPDF](https://mupdf.com/) (libmupdf). read draws them at the output's physical resolution through `wp-viewporter` and `wp-fractional-scale-v1`, so text stays sharp at fractional scales. It's built on [desk](../desk/README.md): the window, keyboard, shm buffers and key repeat.

## Build

On Arch Linux the build needs `gcc`, `make`, `pkgconf`, `wayland`, `wayland-protocols`, `libxkbcommon` and `libmupdf`.

```sh
make
make install      # /usr/local/bin/read; honors PREFIX, BINDIR and DESTDIR
```

`read` is also a shell builtin in bash, zsh and fish, so typing `read paper.pdf` in a shell runs the builtin, not this program. Run it as `command read paper.pdf` (bash, zsh, fish) or by its path. Launchers, desktop entries and `exec` aren't affected.

## Usage

```text
read [-p PAGE] FILE
```

| Option | Meaning |
|---|---|
| `-p`, `--page PAGE` | Open on page PAGE, counting from 1. A page past the end opens the last one |
| `-h`, `--help` | Show help |
| `-v`, `--version` | Show the version |

`FILE` `-` reads the document from standard input (`curl -s URL | command read -`), and read refuses when standard input is a terminal. MuPDF detects the type by content; read is meant for PDFs in this version, though the other formats MuPDF knows (XPS, EPUB, CBZ and others) open too, laid out at MuPDF's default size.

The page fills the window's width, with a small margin, and scrolls when it's taller than the window. A page shorter than the window is centred. Resizing keeps the place on the page. The window title is `name — page N of M`; a page that fails to load or render shows its error there, drawn as a grey box when its size is known, and the other pages can still be read. A floating window starts 90% of the output tall, as wide as the first page at that height.

| Input | Action |
|---|---|
| Page Down, Right | Next page |
| Page Up, Left | Previous page |
| Space, Shift+Space | Down or up a screen; at the page's edge, on to the next or previous page |
| Down, Up, `j`, `k` | Scroll; at the page's edge, on to the next or previous page |
| Wheel, touchpad | Scroll. A wheel notch at the edge turns the page; a touchpad needs a little more push past the edge |
| Mouse side buttons | Next, previous page |
| Home, End | First, last page |
| `q`, Escape | Close |

Held keys repeat at the compositor's rate.

Pages render on the main thread in this version, so a very heavy page (a large scan, a dense map) holds up input while it draws. A page's render is limited to 256 MiB; a page that would need more (a long receipt at full width) is drawn narrower instead.

MuPDF's warnings about damaged files are printed to standard error as `read: warning: ...`. Encrypted documents that need a password aren't supported yet and are refused.

## Exit status

| Status | Meaning |
|---|---|
| 0 | The window was closed |
| 1 | The document couldn't be opened, or the Wayland connection failed |
| 2 | Usage error |

## Manual verification on dwl

- [ ] A text PDF, a scanned PDF and a large one (500+ pages) open; the first page is sharp at 1× and at a fractional scale
- [ ] Resizing (tile ↔ float, `Super+Space`) refits the width at once and keeps the place
- [ ] Space walks through a page and on to the next; Shift+Space walks back to the previous page's bottom
- [ ] The wheel turns pages at the edges; a touchpad does too, without flipping several pages in one swipe
- [ ] A damaged or non-PDF file says why and exits 1
- [ ] `-p 40` opens on page 40; `-p 9999` opens the last page
- [ ] `cat paper.pdf | command read -` works
