# files in callia roadmap

Plan for rewriting files' interface in callia: the window, its toolbar, sidebar, views, menus and dialogs in Lua on callia's app toolkit, with the work that isn't UI kept in C as a callia module. Written 2026-12-06. It's the third and largest step of callia 2.0's ports ([callia-roadmap.md](callia-roadmap.md#20-decided-2026-12-04-after-10-callia-as-the-toolkit-for-the-apps)), after vol's mixer, blue and net as windows and view, and the one 2.0 calls "the biggest win and the biggest test". The C files this replaces is in [files-roadmap.md](files-roadmap.md).

## Why

files is 11,400 lines of C (`files.c` 10,176, `portal.c` 764, `files.h` 482), and most of it is UI drawn by hand on the CPU: about 60 `paint_*` and `draw_*` functions, its own menus, dialogs, text fields, tooltips, hit testing, scrolling and layout. Each change to how it looks means C, a rebuild and a restart, and it doesn't share callia's look: no glass, no springs, its own radii and buttons. In callia the interface becomes a few thousand lines of Lua that reload on save, read the shared `style` and `ui`, and animate like the rest of the desktop, while the parts that need C (listing, thumbnails, copying, the portal) stay C and get smaller.

## Starting point (2026-12-06)

- files 0.6 is feature-complete, with 1.0's week of use and fuzzing to go. 1.0 is done on the C version first: it's the reference the Lua one is checked against.
- callia 0.9 has `Window`, partial rebuilds, the virtualised `Scroll` (fixed row heights), `Popup`, the keyboard and Tab focus, one-line text fields, `ui`, and `fonts`. 0.10 adds a title bar with room for widgets.
- What callia doesn't have yet and files needs: submenus, drag and drop, the clipboard beyond text, more than one window per app (dialogs), a grid in the virtualised `Scroll` (the icon view), textures from C (thumbnails), tooltips, resizable column headers, cursor shapes per widget, and a Lua binding for the filesystem.

## Decisions

- **The split.** C does what's slow, unsafe or system-facing; Lua does everything you see.

  | Stays C (a callia module, `fs`) | Becomes Lua (`apps/files.lua` and its `lib/files/`) |
  |---|---|
  | Listing, `stat`, natural sort, filtering, the watch | The window, tabs, toolbar, crumbs, path field and its suggestions, search |
  | MIME types, desktop entries, `mimeapps.list`, launching (desk's `-DDESK_APPS`) | The sidebar of places, bookmarks and drives |
  | Thumbnails on a worker thread, the thumbnail cache | The list view with columns, the icon view, zoom |
  | Folder sizes and counts on a worker | Selection: click, Ctrl, Shift, rubber band, type to select |
  | Copy, move, trash, restore, delete, undo, conflict questions as a job queue on a worker | Menus, Open with, the dialogs, properties, the progress strip, notices, tooltips |
  | Bookmarks file, places, mounts, the trash's `.trashinfo` | Inline rename, new folder |
  | State and `files.conf` (read and written as now) | The picker's bar and its filters |
  | The portal backend (`portal.c`) | |

- **Same files, same behaviour.** The Lua files reads and writes the same `files.conf`, state file, per-folder views, bookmarks (GTK's `bookmarks` file) and thumbnail cache as the C one, with the same keys and the same menus. Switching between them while they're both installed changes nothing for the user.
- **`fs` is a callia module, not a service.** A module loaded by `require "fs"` in the app's process only; the shell never loads it. Each slow call takes a callback (`fs.copy(paths, dest, { on_progress, on_ask, on_done })`) and runs on desk's worker, handing results back through the loop's eventfd, so the window never blocks.
- **The C comes from files.c, not new code.** `listing_read`, `natural_compare`, the thumbnailer, the sizer, the worker's `copy_tree`, `move_tree`, `trash_one` and the undo log are moved into `callia/fs.c` (or desk, where another app wants them) with their checks. They're already the tested part.
- **The portal stays C and stays small.** `portal.c` becomes `files-portal`, its own binary, unchanged except that it starts `callia app files --pick` or `--save` instead of `files --pick`. The dialog crashing still never takes the service down.
- **`files` stays the command.** Once the Lua version replaces the C one, `files` is a small script (`exec callia app files "$@"`), so keys, desktop entries and `xdg-open` don't change.
- **Dialogs become real windows**, which files' roadmap left for after 1.0: Delete, Empty trash, Replace, Properties and Open with as xdg dialog toplevels parented to the main window, draggable, and snapped by livia like any window.
- **Tabs move into the title bar** (callia 0.10), browser style, with the toolbar below them. In livia's tiling mode, where the bar is a slim toolbar, the tabs stay.

## What callia needs first

Each goes into callia itself, for every app, not into files.

| Piece | For | Notes |
|---|---|---|
| `fs` module and the module loading for apps | Everything | Where app modules live and how they're built is 2.0's open question; settled here: `callia/modules/NAME.c` linked into callia, loaded only by `require` |
| Textures from C | Thumbnails | `Image { texture = handle }`, uploaded once, freed with the handle |
| A grid in the virtualised `Scroll` | The icon view | `columns = function(width) … end`; rows of tiles, still fixed height |
| Several windows per app, dialogs | The dialogs | `Window { parent = main, modal = true }` |
| Submenus | Open with, New, Sort by | Already on callia's later list |
| Drag and drop | Moving files, drops from other apps | `wl_data_device` as source and target, `text/uri-list`, actions (copy, move, ask), a drag icon |
| The clipboard with file lists | Cut, copy, paste | `x-special/gnome-copied-files` and `text/uri-list`, as files does now |
| Tooltips | Truncated names, toolbar buttons | A `tip` property, shown after a pause, in a popup |
| Resizable, sortable column headers | The list view | A `ui.columns` widget in `lib/ui.lua` |
| Cursor shapes per widget | Column dividers, the sidebar edge | `cursor = "col-resize"` through cursor-shape |
| Multi-line text field | Not needed | Rename stays one line |

## 0.1: Browse

- `apps/files.lua`: one tab, the toolbar (back, forward, up, the crumbs), the list view in a virtualised `Scroll` with name, size and modified columns, icons as the same Nerd Font glyphs and colours.
- Double click opens a folder or a file (through `fs.open`, desk's launching); Backspace and Alt+Left go back.
- The watch refreshes the listing in place, with rows that animate in and out (keyed by name).
- Hidden files toggle (Ctrl+H), sorting by column.
- Measured against the C files: a 10,000-entry folder (`/usr/lib`) scrolled at the output's refresh rate, time to the first frame under 100 ms, memory next to the C version's.

Done when it browses the whole tree as the C one does and meets the three numbers. If it doesn't, 2.0's fallback (several apps in one process) is decided here, before any more is written.

## 0.2: The window around it

- The sidebar: places, bookmarks, drives, the trash, resizable and hideable, the same order as the C one.
- Tabs in the title bar (Ctrl+T, Ctrl+W, Ctrl+Tab, middle click to close).
- The path field (Ctrl+L) with suggestions, and search as you type in the current folder.
- The icon view with thumbnails, zoom (Ctrl+wheel, Ctrl+plus and minus), per-folder views remembered.
- Folder sizes from the sizer.

## 0.3: Selecting and menus

- Click, Ctrl+click, Shift+click, rubber band, Ctrl+A, type to select.
- The right-click menu, Open with as a submenu, the "Other application…" dialog the C version put off, bookmarking a folder.
- Hover and tooltips; the keys from files-roadmap's 0.3 (F2, Delete, Ctrl+C and the rest).

## 0.4: Doing things

- Cut, copy, paste through the clipboard, also with other apps.
- Rename in place, new folder, trash, restore, delete, empty trash, undo (Ctrl+Z).
- The job queue's progress in a strip at the bottom with cancel; conflicts asked in a Replace dialog window (replace, skip, keep both, for all).
- Drag and drop inside files, between its windows, and with other apps (a browser's upload, an image dragged out to view).
- Properties as a window.

## 0.5: The picker

- `--pick` and `--save`: the same window with the picker's bar (name field, filters, Open or Save and Cancel), as the C one has it.
- `files-portal` starts `callia app files --pick` and `--save`; a browser's upload and download dialogs come up as the Lua files.

## 0.6: Switch over

- Every manual checklist in files-roadmap's 0.1 to 0.6, run again against the Lua version and passing.
- A week as the only file manager and the only file picker.
- `files` becomes the script that runs `callia app files`; `files.desktop`'s Exec stays `files`.
- The C UI is removed: what's left of `files/` is `portal.c` as `files-portal`, the rest moved into `callia/fs.c` or desk. The last C version is tagged `files-c-last` first. Under the restructure ([restructure-roadmap.md](restructure-roadmap.md)) the folder goes, its README's history to `docs/legacy/`.
- Sizes and memory before and after, in the commit message.

## 1.0

- Fuzzing `fs`'s inputs again in their new home (the trash info parser, desktop entries, `mimeapps.list`, the portal's options), and a Lua-side fuzz of odd file names (newlines, invalid UTF-8, 4,000-byte names) through the views.
- A component written to fail (errors in the menu's handlers, a view that throws) leaves the window on its last good tree and never loses a job in progress: jobs live in C.
- README, tag `files-2.0.0` (the C version was 1.x).

## Later, not scheduled

files-roadmap's after-1.0 list carries over and is easier in Lua: archives as folders (libarchive in `fs`), split panes, a preview pane (view's and page's renderers as modules), recursive search, mounting through `mount`.

## Open questions

- Whether the icon view's thumbnails should move to the freedesktop thumbnail cache in `~/.cache/thumbnails` (shared with other apps) instead of files' own, now that it's being touched anyway.
- Whether `fs` belongs in desk so the C apps that remain (page's Open, shot's Save) use the same code.
- Whether the sidebar and places should become a `lib/` module that Settings' folder choosers and the wallpaper picker's folders also use.
