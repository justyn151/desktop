# page roadmap

Implementation plan for page, the document viewer (project 21 in [PLAN.md](../PLAN.md#the-32-projects)), from 0.1 to 1.0. It is pulled forward in Phase 5, right after `vol` and `blue`. 0.1 to 0.4 are built; their checks on dwl are pending.

## Starting point (2026-11-28)

page is one `page.c` and one `page.h`, built on `desk/` like `view` and `files`: a normal xdg-shell window (app ID `page`), mouse first, with keys for everything. It opens PDFs first, then the other formats its library already understands.

There is no document viewer on the system now. `application/pdf` has no default handler, so PDFs from the browser or files open nowhere, or in Helium.

### Decisions

- **libmupdf for parsing and rendering, not poppler.** MuPDF is one C library with a plain C API. It renders a page straight into an RGB(A) pixmap we can copy into a desk canvas, and it covers PDF, XPS, EPUB, MOBI, FB2, CBZ and SVG with the same calls, so the other formats come almost free. poppler would bring cairo and either glib or a C++ API for PDF alone. libmupdf is in `extra` (1.28.6). It's large (about 56 MiB with tesseract and the other dependencies), but it's one package, and it parses and renders PDFs; we don't write a PDF parser. Revisit only if the package goes away.
- **A window on desk, not a terminal viewer.** Pages are images, and terminal image protocols aren't worth it here. page uses the window, keyboard and font layers (`-DDESK_WAYLAND -DDESK_WINDOW -DDESK_KEYBOARD -DDESK_FONT`). The font is for page's own interface (page number, search field, outline). The documents carry their own fonts, which MuPDF renders.
- **Rendering on a worker thread.** A heavy page (scanned, vector-dense maps) can take hundreds of milliseconds. The window shows the last good render scaled, or a blank page with its real size, while the thread works. MuPDF needs one `fz_context` per thread, cloned from the main one with lock callbacks (`fz_locks_context`). Pages are drawn through a display list, built once per page and then rendered at any zoom.
- **Scale-correct like view.** Pages are rendered at physical pixels (zoom × output scale), so text is sharp at 1.25× and 1.5×.
- **Reflowable formats are laid out, not paged.** EPUB, MOBI and FB2 have no fixed pages. MuPDF lays them out for a page size and font size we choose (`fz_layout_document`), and page keeps your place across relayouts with MuPDF's location bookmarks.

### What already exists

| Piece | Where | page uses it for |
|---|---|---|
| xdg-shell window, fractional scale, shm buffers | desk (`DeskWindow`, `DeskBuffer`) | Every frame (0.1) |
| Keyboard, key repeat | desk (`DeskKeyboard`, `DeskRepeat`) | Keys and held scrolling (0.1, 0.2) |
| Fonts with Nerd Font fallback, text width and fitting | desk (`-DDESK_FONT`) | Page counter, outline, search field (0.1, 0.3, 0.4) |
| Canvas fill, clip, blit | desk | Page backgrounds, gaps, the sidebar |
| Zoom around the pointer, pan, mip-level shrinking | `view/view.c` | Zoom and pan (0.2) |
| Cursor shapes, pointer and wheel handling, tabs, the sidebar with a draggable edge, the text field | `files/files.c` | Pointer handling, the outline sidebar (0.3), the search field (0.4) |
| Clipboard (`wl_data_device` source) | `files/files.c` (0.4) | Copying selected text (0.4) |
| A worker thread handing results back to the loop | `files/files.c` (copy and folder sizes) | Page rendering (0.2) |
| INI config, palette, file watch, state paths | desk | Config, dark mode, reload, last page per file (0.5, 0.6) |
| Float rule and centering by exact app ID | dwl (`net`, `blue`, `vol`) | Not needed: page tiles like a browser. Opened from files, it already floats over it |

### What desk gains

Only when a second app really shares it (desk's rule). Candidates:

| Piece | Now in | Shared with |
|---|---|---|
| Clipboard source and offer | files | page (copy text), later `clip` and `note` |
| Single-line text field (cursor, selection, editing keys) | files (path and search fields) | page (search, go to page). This is where the toolkit (project 25) starts |
| Worker thread with an eventfd back to the main loop | files | page |

The text field and clipboard are the first real pieces of the toolkit. page is the second app that needs them, so they move to desk when page 0.4 lands, not before.

---

## 0.1: Open a PDF and turn pages

### Command line

```text
page [-p PAGE] FILE
  FILE    PDF (the other formats come in 0.5). "-" reads stdin.
```

No file prints usage and exits 2. A file MuPDF can't open prints its message and exits 1.

### Work

- Open with `fz_open_document`, count pages, render the current one with `fz_new_pixmap_from_page` at fit-width zoom × scale, convert to the buffer's format, center it on a background.
- Page Down/Page Up, Space/Shift+Space, Left/Right and the wheel turn pages. Home/End go to the first or last page.
- The window title is `name — page N of M`.
- Rendering happens on the main thread in this release. The worker thread comes in 0.2.

### As built

- **Scrolling within the page.** Fit width alone would cut off the bottom of a portrait page in a landscape window, so the page scrolls (Up/Down, `j`/`k`, wheel, touchpad) and scrolling on from its edge turns the page: at once for keys and wheel notches, after 120 logical pixels of push for a touchpad, so one swipe doesn't flip several pages. Space goes down a screen less 10% and then on, Shift+Space back to the previous page's bottom. Page Down/Up and Left/Right turn pages directly. 0.2's continuous scrolling replaces this.
- The place is kept as a fraction of the page's scroll range, so a resize keeps it.
- Pages are rendered with a draw device into a BGRA pixmap cleared to opaque white. On little-endian that is XRGB8888, so it's copied row by row into the buffer with no conversion. Only the current page's render is kept, rebuilt when the page or the zoom changes.
- A render is capped at 256 MiB; a page that would need more is drawn at a smaller zoom.
- A page that fails to load shows its error in the title and the background; one that fails to render gets a grey box of its size. Other pages still work.
- MuPDF's error callback is silenced, since page reports errors itself; its warnings go to stderr as `page: warning: ...`. Each `fz_try` sits in a function of its own, so `-Wclobbered` stays quiet.
- stdin is read whole into memory (up to 1 GiB) and opened with `fz_open_document_with_stream`, `application/pdf` as the fallback type.
- The other formats MuPDF registers (XPS, EPUB, CBZ and others) already open, at MuPDF's default layout. 0.5 makes them proper.
- Encrypted documents that need a password are refused with a message (passwords come in 0.5).
- The mouse's side buttons turn pages until 0.3 makes them back and forward.
- Floating, the window starts at 90% of the output's height and the first page's width at that height.
- No desk changes. page uses `DESK_WAYLAND`, `DESK_WINDOW` and `DESK_KEYBOARD`; the font layer waits for 0.2's page counter.
- Renamed from `read` to `page` after 0.1: `read` is a shell builtin in bash, zsh and fish, so typing it in a shell never reached the program.
- Checked offline: a harness painting frames to PNG through the real `paint` and scrolling code, on the Libertinus sample PDFs, a generated 600-page document, extreme page shapes (200×20000 pt, 14400×100 pt), stdin and a truncated file, under ASan and UBSan with no errors or leaks. Opening the 600-page document and going to its last page takes about 35 ms; a page renders in 1 to 4 ms.

### Checks

- [ ] A text PDF, a scanned PDF and a large one (500+ pages) open; the first page is sharp at 1× and fractional scale
- [ ] A damaged or non-PDF file says why and exits 1
- [ ] `-p 40` opens on page 40; out of range clamps

## 0.2: Continuous scrolling and zoom

- Pages stacked vertically with a gap, scrolled smoothly by the wheel, touchpad, arrows, j/k and dragging with the middle button.
- Zoom: Ctrl+wheel and Ctrl+/- around the pointer; `w` fit width, `z` fit page, `0` 100% (actual size at 96 dpi). The zoom is kept when turning pages.
- Rendering moves to a worker thread with its own cloned `fz_context`. Visible pages are rendered first, then one screen ahead and behind. A cache holds rendered pages at the current zoom, bounded in memory (oldest first out). While zooming, the old renders are scaled until the new ones arrive.
- Display lists are cached per page, so re-rendering at a new zoom doesn't parse the page again.
- A page counter in a corner (`12 / 340`) while scrolling, fading after a second.

### As built

- **Tiles, not whole pages.** Pages render in tiles of at most 1024×1024 buffer pixels, keyed by page, zoom and rectangle. At 3200% only what's on screen is rendered, so a render never needs more than 4 MiB, and 0.1's 256 MiB cap per page is gone. Tiles are copied straight into the buffer: MuPDF draws BGRA into memory page owns, which is XRGB8888 on little-endian.
- **One worker owns the document.** The main thread opens it and bounds every page (16 ms for 5000 pages), then hands it to the worker and never touches it again. The worker has a cloned `fz_context` (the main one is made with pthread mutexes as MuPDF's locks), builds display lists with `fz_new_list_device`, keeps the last 16, and draws tiles from them. 0.3's outline and links will need the document on the main thread too: either a document lock or questions sent to the worker.
- **The queue is replaced, not appended.** Each frame, page works out the missing tiles in priority order (on screen, a screen below, a screen above). When that list changed, it replaces the worker's queue. The tile in progress carries on if it's still wanted, and is stopped through `fz_cookie.abort` otherwise: on a test page of 300,000 curves that takes 2.4 s to render, jumping away showed the new page 10 ms later.
- **The cache** holds 256 MiB or 1024 tiles, whichever comes first, dropping the least recently drawn; tiles drawn in the last frame are never dropped. Holding `j` through 600 pages peaked at 77 MiB.
- **While zooming,** a page missing tiles at the new zoom shows white with the nearest other zoom's tiles scaled over it (nearest neighbour), and they're replaced as the new tiles arrive.
- **Fitting uses the most common page size**, so a fold-out doesn't shrink every page; when every page differs, the first page's size. A document narrower than the window is centred; wider, it scrolls sideways (Shift+wheel, sideways swipes, `h`/`l`, middle drag, and Left/Right).
- **The place is an anchor:** a page and a fraction of its size at a window point. Resizing keeps the point at the window's top; zooming keeps the one under the pointer, which the offline test checked to four decimals (except where the page is narrower than the window and centring wins).
- **Zoom** is kept in logical pixels per point, so moving to an output with another scale keeps the same size on screen. 100% is 96 dpi. Steps are a cube root of 2 (three to a doubling), and Ctrl+touchpad zooms smoothly (×2 per 200 logical pixels). Range 10% (or the fit-page zoom, when smaller) to 3200%.
- **Keys:** Page Down goes to the next page's top; Page Up to this page's top, or the previous one's when already there. Right and Left do the same unless the document is wider than the window. The side buttons do the same until 0.3. Home and End go to the document's start and end.
- **The counter** uses desk's font layer (`sans-serif` at 13 logical pixels) and shows whenever the scroll or zoom changed in a frame, including the first one. After a second the run loop wakes and the counter fades over 300 ms, redrawing each frame.
- Checked offline with a harness driving the real painting, actions and worker: the Libertinus samples, 600 and 5000 page documents, the extreme shapes, the slow page, zoom from 5% to 3200%, under ASan, UBSan and ThreadSanitizer with nothing reported. Paints take under 1.1 ms while scrolling, with the worker busy or not.

### Checks

- [ ] Holding j through a 500-page document stays smooth; memory stays bounded
- [ ] Ctrl+wheel keeps the point under the pointer still
- [ ] A slow page (a big scanned map) never blocks scrolling

## 0.3: Navigation

- **Outline:** a sidebar (F9 or the toolbar button) with the document's table of contents (`fz_load_outline`), folded and unfolded by click, the current section highlighted as you scroll. The edge can be dragged, like files' sidebar.
- **Go to page:** `g` or Ctrl+G opens a small field for a page number or a page label (`iv`, `A-3`).
- **Links:** internal links jump; external ones open with `xdg-open`. The pointer turns into a hand over links.
- **History:** Alt+Left/Right and the mouse's side buttons go back and forward across jumps, as in files.

### As built

- **The worker still owns the document; a lock would have frozen the window.** A display list for a heavy page takes seconds to build, and a lock held through that would stall the main thread whenever it asked anything. Instead, what 0.3 needs is read in the two places that already touch the document. At startup, before the worker starts, the main thread reads the outline and every page's label along with its size (5000 pages in 20 ms, up from 16). The worker loads a page's links when it builds its display list, resolves them (`fz_resolve_link_dest`, named destinations included), and sends them with the page's first result. A page's links are known by the time it's on screen.
- **The outline** is flattened in reading order with each entry's depth, parent, page and place, which makes the sidebar's rows a filter over one array. Entries deeper than 32 are left out, and titles lose control characters. The section being read is the entry starting last above a quarter of the way down the view, or its nearest shown parent when folded away; the sidebar scrolls to keep it in sight only when it changes, so scrolling the sidebar by hand isn't undone.
- **The sidebar** takes its width from the window (at most half), and the pages are laid out in what's left, so fit width refits when it opens, closes or is dragged. Pages are drawn into the buffer at an offset with the buffer's stride. There's no toolbar, so it opens with F9 (as in files) and `o` (as in mark).
- **Go to page** uses desk's `DeskText` (the editing moved to desk with files already), with a label first and then a number, so in a book `5` is the page printed 5. Labels come from `fz_page_label`, kept only when they differ from the number.
- **Links outside the document** run `xdg-open` through `desk_spawn` (`-DDESK_APPS`), detached in their own session, with SIGCHLD ignored. Only `http:`, `https:` and `mailto:` open; a `file:` link in a PDF could otherwise start a program. A link opens on release over the link it was pressed on.
- **History** keeps up to 64 places back and forward as anchors (a page and a fraction of its size at the window's top-left), so they survive zoom and resizing. Links, outline entries, the go-to field, Home and End are jumps; scrolling and Page Down aren't. Backspace goes back too, as in mark; the side buttons now go back and forward instead of turning pages.
- **Notes** in the bottom-left corner show a hovered link's target, and briefly what happened (opening a link, nothing to go back to), fading like the counter.
- Checked offline with the harness on a generated 40-page book (labels i–iv, 1–32, A-1–A-4, a three-level outline with a folded chapter of 20 sections, explicit and named destinations, a citation, a web and a `file:` link) and xdg-open replaced by a logging script: every outline entry, link and label lands where it should, Back and Forward return to the same fraction, folding and sidebar scrolling clamp, the edge stops at half the window, and the 0.2 checks still hold. ASan, UBSan and ThreadSanitizer report nothing.

### Checks

- [ ] A book with a deep outline: clicking entries jumps there, the current section follows scrolling
- [ ] A paper's citation links jump and Back returns to the same spot
- [ ] A web link opens in the browser

## 0.4: Text: search, select, copy

- **Search:** Ctrl+F or `/` opens a field. Matches are highlighted on every rendered page in the accent color, Enter/n and Shift+Enter/N step through them, and the count shows (`3 of 41`). Search runs on the worker thread page by page, so a long document doesn't freeze, and results appear as they're found.
- **Select:** dragging selects text in reading order (`fz_stext_page`), double-click a word, triple-click a line. Ctrl+C copies it, and the primary selection is set too, like deal.
- The clipboard code moves from files to desk here (see above); the text field's editing (`DeskText`) is already there, and the go-to field uses it.

### As built

- **Search runs on the worker, between renders.** The worker's loop takes render and text jobs first, then a waiting copy, then one page of the search (`fz_search_page_number_cb`, which ignores case and gives each match as quads, one per line). Each page's matches come back as a result tagged with the search's generation; a new search bumps it, so stale pages are dropped on both sides. A page's matches are slotted into one array kept in page order, so the marks for a page are a binary search away and the current match's index shifts as earlier pages arrive. The search starts at the view's top and wraps, so the first match found after that point is the one shown, and only when there's none after it does the first one overall win, once the search ends. On a generated 500-page book, "whale" found all 644 matches in 13 ms, the first shown after 2.5 ms, and frames stayed under 0.4 ms meanwhile.
- **Marks are painted over the tiles,** not rendered into them: matches, the current match and the selection are translucent fills over each quad's box, so searching or selecting never re-renders a page.
- **Text for selecting is a job like a tile.** For the pages on screen (when there are 16 or fewer), text jobs follow the visible tiles in the queue; the worker makes `fz_stext_page`s from the display list it has, or straight from the page, and the main thread keeps the last 32. Highlighting uses `fz_highlight_selection` on them each frame.
- **Copying is done by the worker,** which reads each page's text in turn and joins `fz_copy_selection`s, so a selection over hundreds of pages doesn't need them all on the main thread. The clipboard's and the primary selection's copies wait in separate slots, the newest of each winning.
- **Selection order:** by character, the two ends go to MuPDF as they are, and it orders them on a page by reading order, which is what makes two-column papers copy right. Snapped to words or lines, each end is snapped alone and moved to its line's middle (MuPDF's line snap puts the end on the line's bottom edge, where its hit test can land in the other column), and the ends are ordered by their lines' places in the text's reading order.
- **The clipboard moved to desk as `DeskClipboard`** (`-DDESK_CLIPBOARD`), which offers text as both the clipboard and the primary selection. Only the text-offering part moved: files' clipboard also carries files and shares its data device with paste and drag and drop, so it stays until files is moved over separately.
- **Escape** unwinds: the field, then the selection, then the search, then the window; `q` always closes.
- Checked offline with the harness on a generated two-column paper and a 500-page book: reading-order copies across columns, words and lines in both drag directions and across pages, the search count, wrap and stepping, under ASan, UBSan and ThreadSanitizer with nothing reported.

### Checks

- [ ] Searching a 500-page book for a common word stays responsive and finds what `mutool` finds
- [ ] A two-column paper copies in reading order, not across columns
- [ ] Copied text pastes into deal, lead and Helium

## 0.5: More documents

- **Formats:** EPUB, Word (DOCX) and OpenDocument text (ODT) through MuPDF, and markdown through mark's parser. MOBI, FB2, XPS, CBZ and SVG were dropped from the plan (2026-11-29): they wouldn't be used often. Reflowable books get a font size (Ctrl+/- changes it instead of zooming) and a page width from the window; resizing relays out and keeps your place.
- **Markdown:** `mark --html` turns it into HTML for MuPDF, and page becomes the default for markdown, with mark kept as the terminal viewer.
- **Passwords:** an encrypted PDF asks for its password in the window.
- **Reload:** when the file changes on disk (desk's file watch), page reloads it and keeps the page and zoom, for LaTeX and Typst workflows. A half-written file doesn't break it: the old document stays until the new one opens.
- **Dark reading:** `i` toggles a recolored mode, where page white becomes the palette background and black becomes the foreground, applied to the rendered pixmap (images can be left alone with MuPDF's tinting). Off by default.

### Checks

- [ ] An EPUB opens and stays on the same paragraph through zoom and resize
- [ ] A DOCX and an ODT open with their tables and images
- [ ] A markdown README opens by double click, with images, tables, code and working links
- [ ] Recompiling a LaTeX paper while it's open reloads it on the same page
- [ ] A locked PDF opens with the right password and refuses a wrong one

### As built (formats, 2026-11-29)

- **Tested first.** Arch's MuPDF 1.28.6 opens DOCX (and lists XLSX, PPTX and HWPX) as reflowable documents. It opens ODT only when told the type (`application/vnd.oasis.opendocument.text`), since it doesn't map the extension, so page passes the type for `.odt`. Its own markdown handler fails ("cmark autoheaderid extension not found"), which settled using mark.
- **mark's HTML.** mark had an HTML renderer for `make check` only. It's now `mark --html`, plus `--anchors` for GitHub's heading ids (the same slugs mark's pager follows). page spawns `mark --html --anchors -- FILE`, reads the HTML from a pipe, wraps it in a page, and opens it as `text/html` from memory with the file's folder as the archive, so relative images load. `fz_style_document` adds page's stylesheet (MuPDF's CSS subset: headings with rules, shaded code, bordered tables, quotes with a bar).
- **A fixed layout width, not the window's.** Reflowable documents are laid out once at 500 × 700 points with a 12-point em. Zoom scales them like a PDF, so resizing keeps the place with no relayout and no location bookmarks; a new fit, reading width (the window's width capped at 100%), is the default for them. A font size separate from zoom wasn't needed.
- **Markdown as one sheet, kept in pages.** Laid out as one page 10⁶ points tall, a 40,000-word file searched in 2.2 s as a single step, holding up rendering. Laid out in 700-point pages drawn with no gap between them, the same file searches in 84 ms a page at a time, and the joins don't show: MuPDF moves a line that doesn't fit to the next page. The last page is trimmed to its content (a bbox device) plus a margin. The counter is hidden and the title drops page numbers.
- **Links to files.** A link MuPDF can't resolve inside the document, and that isn't `#` alone, is a relative path: one to a document page shows opens a new `page` window (detached), others get a note. (Changed after: see below.)
- `page.desktop` and `make default` came forward from 0.6, with PDF, EPUB, DOCX, ODT and markdown.

### As built (passwords, reload, dark reading, 2026-11-29)

- **Passwords.** `open_document` stops after `fz_authenticate_password` fails with the empty password and sets the reader locked; the rest of opening (layout, pages, outline) moved to `finish_document`, which runs after the right password. While locked, the window paints only the field (a new `ASK_PASSWORD`, drawn as a dot per character) and ignores the pointer; Escape closes. The password is kept for reloads. MuPDF's handlers are now registered once, when the context is made.
- **Reload.** desk's `DeskWatch` on the real path (it sees in-place writes through `IN_CLOSE_WRITE` and replacements through `IN_MOVED_TO`), then 150 ms of quiet. The new version is opened into a scratch reader with the shared context; only when it opens does page stop the worker, drop tiles, layout, text and the old document, move the new one in, restart the worker and lay out around the anchor at the top of the view. History clamps to the new page count; the search restarts with a new flag, `search_quiet`, so its first match doesn't move the view. A truncated PDF opens through MuPDF's repair as a broken document, so a repaired reload (`pdf_was_repaired`) of a document that opened clean is refused as half written.
- **mark and SIGCHLD.** page ignores SIGCHLD for the detached `xdg-open`, which made `waitpid` on mark fail; `run_mark` sets the default action around its run.
- **Dark reading** tints tiles on the main thread as they arrive, not in the worker: brightness (Rec. 601 luma) maps through a table from ink to paper and each channel keeps its offset from that grey, so hues survive (a per-channel tint turned red images cyan and blue links yellow). Toggling drops the tile cache; the worker's display lists make the re-render quick. Around the pages goes 40% darker than the paper so their edges show. MuPDF's own tinting of text only (leaving images) wasn't used: it needs a render-time option per job, and the luma mapping kept figures readable.

### As built (links in the same window, 2026-11-29)

- A link to a document opens it in the window instead of a new one; Ctrl+click still spawns a window. The reader keeps a table of visited files (`struct visited`: path, real path, password, fit and zoom) and every history anchor names its file, so Back and Forward cross files and return to the spot left. The swap is reload's, factored out as `adopt`; the watch moves to the new file. `#fragment`s resolve in the new document. A locked target, or any link from a stdin document, opens in a new window.
- dwl floats page by an exact app-ID rule and centres it on the output, so it opens over the focused window; launched from files it stays centred over files.

## 0.6: Config and integration

- `~/.config/page/page.conf`: `[view] zoom` (fit-width, fit-page or a percent), `page_gap`, `dark` (off, on, follow), `background`; `[render] cache_mb`; `[outline] show`, `width`.
- **Remembered place:** the last page and zoom per file, in `$XDG_STATE_HOME/page/places`, keyed by path and size and modification time. A file that changed opens on the same page if it still exists.
- Colors from the wallpaper's palette, live.
- (`page.desktop` and `make default` came in 0.5.) Files, Helium's downloads and `xdg-open` open documents in page through them.
- files' right-click "Open with" already lists it through the desktop entry.

### Checks

- [ ] Reopening a book returns to the last page
- [ ] Double-clicking a PDF in files opens page floating over files
- [ ] A PDF downloaded in Helium opens in page from the downloads list

### As built (2026-11-29)

- **Config.** `page.conf` is embedded at build time (as mark does) and parsed first as the defaults, then the user's file, which is written when missing. Keys: `[view] zoom`, `page_gap`, `dark` (`off`, `on`, `follow`); `[colors] source` (`palette`, `builtin`), `background` (`auto` or `#RRGGBB`); `[outline] show`, `width`; `[places] remember`; `[render] cache_mb`. The first problem shows in the window's corner as well as on stderr.
- **Colors.** The interface's fixed greys became `struct colors`, filled from page's greys or from the palette (background, foreground, muted, urgent, accent mixed into the section highlight, border, selection). A `DeskWatch` on wall's `colors.conf` recolors open windows; `dark = follow` switches dark reading with the palette's lightness. A light palette's background is darkened 15% around the pages.
- **Places.** `$XDG_STATE_HOME/page/places`, one tab-separated line per file (time used, size, mtime, page, spot, fit, zoom, real path), newest 1000 kept. Written on close and when a link switches files, by re-reading the file and merging this window's entries, then an atomic replace. An unchanged file opens at the exact spot; a changed one at the top of the same page. `-p` wins.
- **Cut-off PDFs.** MuPDF 1.28.6 frees memory twice repairing some truncated PDFs (found under ASan; a plain build segfaults or aborts). A reload now checks for `%%EOF` in the last kilobyte first and waits for the next write when it's missing. Opening a truncated file directly can still crash in MuPDF.

## 1.0: Daily driver

- The checklists above in a fresh session.
- A week as the only PDF and EPUB reader: papers, manuals, a long book, scanned forms. Annoyances go in `docs/page-papercuts.md`.
- Fuzz page's own input: the places file, the command line, the go-to-page field. MuPDF's parsers are fuzzed upstream (OSS-Fuzz), so page's job is to survive its errors, with every `fz_try` in place and a broken page shown as an error box instead of a crash.
- ASan/UBSan run through the sample set, including the worker thread under ThreadSanitizer.
- README, tag `page-1.0.0`.

## After 1.0 (unscheduled)

- Thumbnails: a page grid in the sidebar.
- Two pages side by side (book spread), and a presentation mode (fullscreen, one page, click to advance).
- Forms and annotations (highlight, note), saved with MuPDF's incremental save.
- Printing, once there is a print path on the desktop at all.
- SyncTeX: click in the PDF to jump to the source line in lead, and back.
- Opening from `note` and showing PDFs in `files`' previews.

## Milestone summary

| Version | Milestone |
|---|---|
| 0.1 | One PDF, turn pages, fit width, sharp at any scale |
| 0.2 | Continuous scrolling, zoom around the pointer, rendering on a worker thread with a bounded cache |
| 0.3 | Outline sidebar, go to page, links, back and forward |
| 0.4 | Search with highlights, text selection and copy; text field and clipboard move into desk |
| 0.5 | EPUB, DOCX, ODT and markdown (through mark), the desktop entry; passwords; reload on change; dark reading |
| 0.6 | Config, remembered place per file, palette, desktop entry and default for documents |
| 1.0 | Checks, a week of use, fuzzing and sanitizers, README, tag |
