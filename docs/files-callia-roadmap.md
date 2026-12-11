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
- **Dialogs become real windows**, which files' roadmap left for after 1.0: Delete, Empty trash and Open with as xdg dialog toplevels parented to the main window, draggable, and snapped by livia like any window. Replace and Properties don't: Replace is a side sheet in the window (below) and Properties is the details panel.
- **The design follows ii-p3drovfx's file manager** (decided 2026-12-10, after reading [P3DROVFX/ii-p3drovfx](https://github.com/P3DROVFX/ii-p3drovfx)'s `apps/filemanager/`): its layout, its pieces and its look, described in "The look" below, in callia's `style` and shapes. Not its backend: it runs a C++ or Python helper as a new process for every call and talks JSON; `fs` stays in the app's process. Nor its extras' backends, which are Python scripts; ours are C in `fs` or desk, or a command run through desk's spawn where a tool already does the job (`git`, `gh`, `lsblk`).
- **Folder art and file art live in `lib/`** (`lib/fileart.lua`, decided 2026-12-10), not in files, so the shell draws files the same way: the desktop's icons, the launcher's file results, the dock's folders.
- **Tabs move into the title bar** (callia 0.10), browser style, with the toolbar below them. In livia's tiling mode, where the bar is a slim toolbar, the tabs stay.

## The look

Taken from ii-p3drovfx's file manager, which follows Material 3 Expressive as its `docs/design/material3-expressive.md` lays it out, the same reference callia's shell follows: no borders, colour pairs that never cross (text on a container is that container's `on_` colour), shapes that change with state, condensed digits, springs with overshoot. Sizes below are theirs, at a rounding scale of 1; ours go through `style.round`.

**The frame.** The window is `style.window`. Everything sits on it as rounded panes on `container_low` with a 12 px gap: the sidebar, each folder pane (radius 28), the details panel. No lines between them; the gaps do that.

- **Tab bar** (52 high): the active tab (46 high) is `container_low` and joins the toolbar below it, with inverted rounded corners where it meets it. Inactive tabs are 40 high pills, their close button shown on hover. A split tab names both panes' folders with a short divider between. At the right, the split pill and the window's close as a circle that becomes a `cookie7` on hover.
- **Toolbar** (64 high, radius 26, `container_low`): back, forward and up as buttons that widen while pressed (46 to 58 px), the crumbs in a pill (44 high, radius 22, a layer up), a search box that grows when focused, the edit actions, a More pill that opens in place, split buttons for New and View, and the details panel's toggle.
- **Sidebar**: 276 px open, a 76 px rail closed, the width on a spring. Places, bookmarks, drives and the trash as rail items in collapsible sections, the selected one in `secondary_container`. Drives show how full they are as a bar. The user's name and host at the top.
- **Split panes**: each pane gets a 48 px header with its folder in a pill (radius 12 when it's the active pane, 16 when not, morphing between them), its full path, and a close button. A round swap button between the two turns half a turn each time it's used.

**The folder view.**

- **Tiles**: on `container_low`, hover as a 6% `on_surface` overlay, selected as `secondary_container`, a drop target as `tertiary_container`. A tile's thumbnail rounds from 13% of its size to 24% when selected. Pills over the thumbnail for the extension, the size, and a folder's item count (22 high, 10 px text, glass over images).
- **Tile sizes** as a few fixed steps on a slider, not free zoom, so thumbnails come in a few sizes and cache well.
- **List rows**: height grows with the same size step (38 to 88 px); the icon rounds from 8 to 16 px and becomes a circle when the row is selected. Name over a line of details in `on_variant`.
- **Folder art** instead of a glyph: the folder's back in a darker shade, up to two sheets peeking out of it (the first two images inside, or plain sheets when it holds anything), and the front in a hue's container. On hover the sheets lift 9% one after the other (40 ms apart); while something is dragged over it they lift 14% and the front tilts open. Each folder's hue comes from its name (Pictures, Music and the rest get their own) or from the user's choice.
- **File art**: each kind drawn in its own way rather than one icon: images and videos as their thumbnails, code with its language's colour and name, spreadsheets as a little grid, slides, archives, disc images, fonts (an "Aa" in the font itself), audio, ebooks, keys, logs and so on, about 25 kinds. Simple icons (a plain glyph in a hue's container) as a setting for those who want them.
- **Hues**: besides primary, secondary and tertiary, blue, amber, rose and violet made by taking the palette's primary and container tones and turning their hue, so they hold their contrast in light and dark and with any wallpaper. Used for folders, kinds and tags; in `style` as `style.hue(name)` returning a container, its text and an accent.
- **Selecting**: a left drag anywhere in the view draws the rubber band (the view doesn't scroll by dragging), with a translucent `primary` box. Type to select shows what's typed in a pill.
- **The selection bar** (dropped: the right-click menu does it, and it covered the list) floats over the bottom of the view while anything is selected (54 high, radius 30, `primary_container`): the count in large condensed digits, then the action that suits the selection (Open, Extract, Set as wallpaper, Play, Install…) as a filled pill, up to three more, the usual actions in a menu, and a close button. It slides up on a spring.
- **Filter chips** for kinds (images, documents, music…) under the toolbar when the folder holds more than one kind, and a floating New button in the corner that widens into its label on hover (dropped: New is in the right-click menu and Ctrl+Shift+N).

**Around it.**

- **Transfers** as a stack of cards at the foot of the sidebar instead of a strip: the current job on top (radius 26, `container_high`, `tertiary_container` when done) with source and destination in shapes (a `cookie6` and a `clover4`), the percentage in 48 px condensed digits, speed and time left, a wavy progress bar, and pause or resume and cancel. Other jobs peek out behind it and list out on click. In the rail, a 60 px wavy ring with the percentage.
- **Conflicts** in a side sheet that slides in from the right while a job waits: both files side by side (thumbnail, size, date, the newer marked), then Replace, Skip, Keep both, and "for all".
- **The details panel**: a side sheet, 352 px or 520 px wide for an image's preview, pushing the view aside rather than covering it. What it shows depends on what's selected: one file (preview, kind, size, dates, permissions, the folder it's in, Open with), several (count, total size, kinds), a folder (its size from the sizer, counts, what's biggest inside), a drive (used and free, its device and filesystem), the trash, or nothing (the folder itself).
- **Typography**: the interface in `style.font`; numbers that matter (counts, percentages, sizes in the panels) in `style`'s condensed digits (`digits`, `digits_bold`); titles in the wide display voice.
- **Motion**: springs from `style` for everything that moves. Selection, hover and drop colours as short fades (120 to 150 ms). Shapes morph on `style.morph`. Nothing pulses and nothing grows as decoration. Reduced motion turns lifts, tilts and morphs into fades.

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
| Side sheets | Conflicts, the details panel | A pane that slides in from the window's edge and pushes the content aside; `lib/ui.lua` |
| Inverted corners | The active tab joining the toolbar | Already there: `style.fillet`, the bar's concave corners |
| Hues | Folders, kinds, tags | `style.hue(name)`: a hue turned from primary's tones, as above |
| 3D tilt | A folder's front opening under a drag | A perspective `rotation_x` on a node, or faked with a scale on one axis if that's too much for the renderer |
| Multi-line text field | Not needed | Rename stays one line |

## 0.1: Browse

- `apps/files.lua`: one tab, the toolbar (back, forward, up, the crumbs), the list view in a virtualised `Scroll` with name, size and modified columns, in the look above: folder art and file art from the start (simple icons until the kinds are drawn), rows sized by the size step.
- Double click opens a folder or a file (through `fs.open`, desk's launching); Backspace and Alt+Left go back.
- The watch refreshes the listing in place, with rows that animate in and out (keyed by name).
- Hidden files toggle (Ctrl+H), sorting by column.
- Measured against the C files: a 10,000-entry folder (`/usr/lib`) scrolled at the output's refresh rate, time to the first frame under 100 ms, memory next to the C version's.

Done when it browses the whole tree as the C one does and meets the three numbers. If it doesn't, 2.0's fallback (several apps in one process) is decided here, before any more is written.

Status (2026-12-10): built. `callia/modules/fs.c` (the listing, natural order and `fstatat` copied from files.c, a worker thread, an inotify watch per folder kept, the last 16 kept; `fs.open` through desk's `-DDESK_APPS`, now in callia's build), `require "fs"` only in apps, `lib/fileart.lua` (kinds, folder art, file tiles), `style.hue`, and `apps/files.lua` (395 lines). Checked offscreen (`--snapshot`, with fs reading in place) and in a headless livia: listing, a folder without permission, an empty one, sorting, the watch (a file made and one deleted showed in place). Not yet: double click, keys and hover by hand in the session.

The three numbers, headless (pixman livia, so callia drew through llvmpipe):

- **Time to the first frame:** a 10,000-file folder and `/usr/lib` (4,031) were listed within 10 ms of the script starting (the clock's step); building the rows from them takes 14 ms (`/usr/lib`) and 23 ms (10,000), the reading included. Met, for files' part; callia's own start (EGL and fonts) comes before it, the same for every app.
- **Scrolling at the refresh rate:** only `Scroll`'s rows near the view are built, whatever the count; not measured yet, needs the real session.
- **Memory:** not met. files in callia was 290 MB RSS, 126 MB anonymous on the 10,000-file folder; the C files 19 MB and 3.7 MB. But Tasks (`callia app todo`) is 281 MB and 116 MB in the same session: files itself costs about 10 MB, and the rest is a callia process (its heap 105 MB, LLVM and the GL drivers 125 MB, mostly shared). That's the cost 2.0's fallback is about, so it's to be decided here: measure in the real session first (the GPU's driver instead of llvmpipe), then keep one process per app or go to several apps in one process.

  On the laptop, in the real session (2026-12-10): 154 MB RSS (Pss 97 MB), 77 MB anonymous, against 290 and 126 headless: the GPU's driver instead of llvmpipe and its LLVM. Decided: one process per app stays; the several-apps-in-one-process fallback isn't taken.

## 0.2: The window around it

- The sidebar: places, bookmarks, drives, the trash, resizable and hideable, the same order as the C one.
- Tabs in the title bar (Ctrl+T, Ctrl+W, Ctrl+Tab, middle click to close).
- The path field (Ctrl+L) with suggestions, and search as you type in the current folder.
- The icon view with thumbnails, folder art with its peeking sheets, the size steps on a slider (and Ctrl+wheel, Ctrl+plus and minus), per-folder views remembered.
- Folder sizes from the sizer.
- Filter chips for kinds, the floating New button.
- Split panes (F3, and a tab's split pill): two folders in one tab, each with its own header, history and selection, the swap button between them, and dragging from one to the other.
- The details panel (Alt+Enter, and the toolbar's toggle) with what it shows for each kind of selection.

Status (2026-12-10): built. `modules/fs.c` gained thumbnails (the freedesktop cache, read or made on the worker after the listings, as `memory:` images, the last 400 kept), folder sizes (a sizer thread of its own, a long count giving way to short ones), mounts (re-read when `/proc/self/mountinfo` changes), `stat`, `usage`, `make`, `apps` and `open` with an application. `lib/files/store.lua` reads and writes the C files' settings, state and per-folder views, so the two agree while both exist; `lib/files/places.lua` is the C sidebar's list and order. `require "a.b"` finds `lib/a/b.lua`. `apps/files.lua` has all of the list above but:

- the tabs sit over the toolbar, the active one joined to it with fillets, until callia's title bar (0.10) gives them a place in it;
- the size steps are Ctrl+plus, minus and wheel, no slider yet;
- the swap button is in each pane's header rather than between the panes, and dragging from one pane to the other waits for drag and drop (0.3).

Checked offscreen (list, icons with thumbnails, split with a list and icons, the details of an image and of a folder, the path field's suggestions, the rail, the New menu) and in a headless livia (the listing, thumbnails coming in, the watch). Memory as 0.1's: 292 MB RSS headless. Not yet: keys, dragging the sidebar's edge and the popups by hand in the session.

## 0.3: Selecting and menus

- Click, Ctrl+click, Shift+click, rubber band, Ctrl+A, type to select.
- The right-click menu, Open with as a submenu, the "Other application…" dialog the C version put off, bookmarking a folder.
- Hover and tooltips; the keys from files-roadmap's 0.3 (F2, Delete, Ctrl+C and the rest).
- The selection bar with the actions that suit each kind of file.

Status (2026-12-11): built. Each pane keeps a chosen set beside its cursor; click, Ctrl+click, Shift+click (from the last clicked), Shift with the moving keys, Ctrl+A and type to select (the same letter again goes on to the next) choose, and a drag from empty space is a rubber band over the Scroll's content (`callia.bounds` now gives a Scroll's `scroll`, and works in a Window, on it). The right-click menu is one `ui.menu` at the pointer whose pages (Open with's applications, Sort by) take its place with a way back, since callia shows no popup in a popup; it has the C menus' items that don't wait for 0.4 (Open, Open in new tab, Open with, Run, Copy path, Add to and Remove from sidebar, Select all, Properties; New folder and file, Show hidden files, Sort by, the view, Refresh), and the sidebar's places have one. "Other application…" is a side sheet of `fs.all_apps()` with a search, and "Always use" writes the default through desk (`fs.set_default`). `fs.run` starts executables, scripts in the terminal. The selection bar and the New button were built and then taken out (2026-12-11): the right-click menu already does what they did, and the bar over the list got in the way. Tooltips on the toolbar name the keys. Callia fixes on the way: a box that draws and handles nothing lets the pointer through (0.2's New button took the list's clicks and wheel), and keys no longer go to passive popups (the path's suggestions took them).

Checked in a headless livia driven by livia's probe (clicks, Ctrl and Shift clicks, the band, the menus, the keys), offscreen for the sheet, the bar and several chosen in the details, and `fs.set_default`, `fs.run` and the bookmarks against a scratch config. Copy path goes through `wl-copy` until callia has a clipboard of its own (0.4's cut, copy and paste need one).

## 0.4: Doing things

- Cut, copy, paste through the clipboard, also with other apps.
- Rename in place, new folder, trash, restore, delete, empty trash, undo (Ctrl+Z).
- The job queue as the transfer cards (pause, resume, cancel, the queue behind), and the ring in the rail; conflicts asked in the side sheet (replace, skip, keep both, for all) while the job waits.
- Batch rename (several selected, F2): find and replace, numbering, case, with a preview of each new name.
- Compress and extract, through `bsdtar` from desk's spawn.
- Drag and drop inside files, between its windows, and with other apps (a browser's upload, an image dragged out to view).
- Properties as the details panel pinned to a file (Properties in the menu, `--properties` from FileManager1).

Status (2026-12-11), the first part: jobs, the trash, renaming and undo. `fs` gained a second half in C, `modules/transfer.c`, with files.c's jobs moved over as they were (one at a time on a worker, a copy written to a hidden file and renamed into place, nothing followed through a link or onto another drive, a taken name holding the job with a question) and its rules on what may change (home, the trash, `[safety] writable`, root), now in C under every call that changes something, `fs.make` included. Paused jobs wait in place and the next runs meanwhile when one hadn't started. In the window: rename in place (callia's `Input` gained `select`, so the name's stem is chosen), New folder and New file renamed at once, the trash, restore and Empty trash, Delete for good asked in a dialog in the window (callia has no dialog windows yet), Cut, Copy and Paste within files, Copy or Move to a split's other pane, Ctrl+Z for the last change, the transfer card at the foot of the sidebar (cookie and clover, the percentage in condensed digits, a wavy bar, speed and time left, pause and stop, the queue peeking out under it and listed on a click, done in `tertiary_container`), a ring in the rail, and the conflict side sheet with both files and which is newer. The selection bar and the New button were dropped on the way (the right-click menu does what they did). Checked in a headless livia at 1440x900: renaming and undoing it, the trash and back, a paste that asked (Keep both, then undo sending the copy to the trash), a new folder named and deleted for good, a 30,300-file copy paused at 59% and resumed, a second job queued behind it, the trash's menu and `/usr` refused. Next: the clipboard with other apps (callia needs `wl_data_device` for files), drag and drop, batch rename, archives and Properties.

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

## 1.x: The extras

ii-p3drovfx's file manager does much more than browse; these come after 1.0, each its own release, in this order unless one turns out to be wanted sooner. Each is a page that opens like a folder (in the sidebar and in the crumbs), loaded only when opened.

- **1.1 Home**: a page of blocks on a 12-column grid, rearranged by dragging in an edit mode, each block in a small, medium or large size, hidden blocks kept in a tray. Blocks: recent files, favourite folders, drives and how full they are, pictures and videos lately added, the downloads folder, what's taking space, the trash. Open with Home as the first tab is a setting.
- **1.2 Disk usage**: a folder's contents as a map of nested rectangles sized by what they take, from the sizer, coloured by kind, clicked into; the biggest files and folders beside it, and moving them to the trash from there.
- **1.3 Smart folders and tags**: saved searches that show as folders (by kind, size, date, name), and tags on files (stored in `user.xdg.tags` extended attributes, with a file of their own where the filesystem has none), shown as coloured dots and as folders in the sidebar.
- **1.4 Rules**: "when a file lands in this folder and matches this, move, copy, rename or tag it", run by the watch while files is open and by a small timer of callia's while it isn't. A log of what each rule did and undo for each.
- **1.5 Repositories**: folders that are Git repositories marked as such, with a page for each (branch, changes, commits, branches) from `git`, and pull requests and CI status from `gh` when it's signed in. A Git column in the list view.
- **1.6 Games**: the games installed by Steam, Heroic and Lutris (and plain folders the user adds) as a page of covers, with their size and where they are, opened by their launcher.
- **1.7 Workspaces**: a named set of folders and the apps to go with them, opened together into tabs and windows.
- **1.8 Network and phones**: connecting to SMB and SFTP servers (through gvfs's `gio mount` or `rclone`), rclone remotes, and phones over MTP or KDE Connect, shown as drives. Thumbnails stay off on MTP, PTP and AFC, which slow to a crawl when asked for many files at once.

## Later, not scheduled

files-roadmap's after-1.0 list carries over and is easier in Lua: archives as folders (libarchive in `fs`), a preview pane (view's and page's renderers as modules) in the details panel, recursive search. Split panes and mounting moved into the milestones above.

## Open questions

- Whether the icon view's thumbnails should move to the freedesktop thumbnail cache in `~/.cache/thumbnails` (shared with other apps) instead of files' own, now that it's being touched anyway.
- Whether `fs` belongs in desk so the C apps that remain (page's Open, shot's Save) use the same code.
- Whether the sidebar and places should become a `lib/` module that Settings' folder choosers and the wallpaper picker's folders also use.
