# clip roadmap

Implementation plan for clip, the clipboard manager (project 12 in [PLAN.md](../PLAN.md#the-32-projects)), from 0.1 to 1.0. It was pulled forward on 2026-11-30, after notify 0.4. clip does two jobs. It keeps the latest copy alive after the app it came from closes, and it keeps a history that a customized `run` can search, where picking an entry puts it back on the clipboard.

## Starting point (2026-11-30)

There is no clipboard manager on the system. On Wayland the clipboard is a promise, not a copy: the app that copied keeps the data and sends it to whoever pastes. Close that app and the clipboard empties. That's the case for page and files, which hold their own copies (desk's `DeskClipboard`, files' `x-special/gnome-copied-files` offer), and for deal and Helium. `wl-clipboard` is installed (`wl-copy`, `wl-paste`) and nothing else: no cliphist, no clipman, no wl-clip-persist.

The compositor is ready. dwl creates both data-control managers (`wlr_data_control_manager_v1_create` and `wlr_ext_data_control_manager_v1_create` in `dwl/dwl.c`) and the primary selection manager. shot already copies through `ext_data_control_v1` (its `struct clipboard` in `shot/shot.c`), so the protocol code and its build rules exist in the repo.

`run` is a single row: a layer surface at the bar's edge with a prompt, the input and a page of matches side by side. It holds keyboard focus until it closes. Its catalog is built in `run.c` from `PATH` and desktop entries, with its own font, keyboard and layer-shell code. It isn't on desk yet (Phase 3 steps 4 to 6).

clip is one `clip.c` and one `clip.h` on desk, like the other apps.

### Decisions

- **One daemon watches the clipboard through `ext_data_control_v1`.** This protocol lets a client see and set the selection without focus. It's the staged one, and shot already uses it. The older `zwlr_data_control_v1` is the fallback only if a client turns out to need it. Nothing does today.
- **Read every copy eagerly, take over only when the clipboard empties.** On each new selection clip reads the offer's types into memory. It doesn't claim the selection itself while the app that copied is still running. Apps check whether they still own the clipboard: files' cut and paste depends on it, and Helium's "copy, then paste the rich version" too. When the selection goes empty because the source quit, clip offers its saved copy with the same types. This is wl-clip-persist's "on close" approach rather than its "always" one, and it's the one that breaks nothing.
- **Not every type is kept.** clip prefers `text/plain;charset=utf-8` (then `UTF8_STRING`, `text/plain`), keeps `text/html` and `text/uri-list` beside it when offered, `x-special/gnome-copied-files` so files' copies survive, and one image type (`image/png` first, otherwise the first `image/*`). Chromium's private types (`chromium/x-*`) and anything else are skipped. When the copy is re-offered after its source quit, it offers what was kept. Pasting into the same kind of app then still works, but app-private formats are lost.
- **Limits on reading.** A type larger than 32 MiB is skipped, and a read that stalls for 2 seconds is abandoned. A source that hangs must not freeze the daemon. Reads run without blocking in the poll loop, one pipe per type, as shot's writer already does in the other direction.
- **Passwords are left out.** An offer that carries `x-kde-passwordManagerHint` with the value `secret` isn't read, isn't stored and isn't kept alive after its source quits. KeePassXC and other password managers send it. Browser password extensions don't, so `clip pause` (0.4) and deleting from the picker are the fallback. The data-control protocol doesn't say which app copied, so "ignore app X" isn't possible.
- **The primary selection isn't in the history.** It changes on every drag of the mouse, and storing it would flood the list with half-selections. Keeping it alive after its source quits is a config option, off by default (0.4).
- **History lives on disk, private.** `$XDG_STATE_HOME/clip/` (mode 0700): one index file and one file per entry's data (0600). Written atomically with desk's atomic write. Unlike notify's history, a clipboard history that's lost on reboot loses what people actually want back. Defaults: 200 entries, 64 MiB in total, nothing older than 14 days, all in the config. `clip clear` wipes it.
- **The same copy twice is one entry.** It's hashed over its main type's bytes. Copying something already in the history moves it to the top instead of adding it again.
- **Superseded 2026-12-03: the picker is built in callia (`clipboard.lua`, after callia 1.0, which now comes before clip), not in run. clip's daemon and its `org.desk.Clip` interface are unchanged; 0.3 below waits for callia and `run --menu` is no longer planned.** The original decision: **run grows a menu mode, and clip uses it.** Rather than teaching run where clip keeps its history, `run --menu` reads entries from standard input and prints the chosen one, like dmenu. clip drives it: `clip pick` feeds the history in, and it puts the pick back on the clipboard. run stays the one search-as-you-type list. Its matching, ranking, colors, scale and dwl placement come along unchanged. Later pickers (`power`, `mount`) can use the same mode. This is how the "customized run" in PLAN.md is built.
- **The daemon serves the clipboard after a pick, not the picker.** `run --menu` and `clip pick` exit straight away. `clip pick` asks the daemon to offer the entry, so the copy stays on the clipboard however long it takes to paste.
- **The command mode talks to the daemon over sd-bus.** notify, bar, blue and files already do. clip exports `org.desk.Clip` on `/org/desk/Clip`. Commands go through the bus, and bar can later read state from it without a second protocol.
- **Started by dwl, not by D-Bus activation.** A clipboard manager has to run before the first copy, not on first use. dwl's startup command starts `clip` beside bar. The `.service` file is still installed, so `clip pick` works if the daemon died. In that case copies made while it was down are missing.
- **Pasting is left to the user.** A pick sets the clipboard, and Ctrl+V (or Ctrl+Shift+V in deal) pastes it. Typing it into the focused window would need a virtual keyboard (`wtype`, not installed), and that can wait.
- **One `poll` loop, no threads.** The Wayland fd, the bus fd, the open read and write pipes, a timerfd for stalled reads and the config watch.

### What already exists

| Piece | Where | clip uses it for |
|---|---|---|
| `ext_data_control_v1` source and device, one writer process per paste | `shot/shot.c` | Watching and offering the selection (0.1) |
| Data-control managers and primary selection | dwl | Both, without changes (0.1) |
| Atomic files, config paths, INI config, `desk_write_default` | desk | History on disk (0.2), `clip.conf` (0.4) |
| File watch (`DeskWatch`) | desk | Live config reload (0.4) |
| sd-bus object vtables, name requests, `.service` install | notify, `files/portal.c` | `org.desk.Clip` (0.2) |
| Image decoding (PNG, JPEG, optional GIF and WebP) | desk (`-DDESK_IMAGE`) | An image's size for its label (0.3) |
| Search as you type, ranking, the row, palette, bar placement | run | The picker (0.3) |
| Startup command | dwl | Starting the daemon (0.1) |

### What desk gains

Only when a second app really shares it (desk's rule):

| Piece | Now in | Shared with |
|---|---|---|
| `ext_data_control_v1` setup: binding the manager, a device for the seat, a source that offers bytes by type, one writer per paste | shot | clip from 0.1. shot moves onto it when it reaches 1.0, checked against its README |

The data-control code moves into desk once clip needs the same source shot has. Reading offers is clip's alone, so that part stays in `clip.c`.

---

## Progress

- **2026-12-07: 0.1 to 0.3 done.** One `clip.c` (with `clip.h`): the daemon, the history and the commands, checked headless with `wl-copy` and `wl-paste` ([README](../apps/clip/README.md#checks); the real-app checks wait for use). Changed from the plan: livia, not dwl, so nothing in the compositor starts it. callia's `clipboard.lua` runs `clip follow`, which starts the daemon when none owns `org.desk.Clip` and prints `changed N` at every change, and `exec.watch` starts it again if it quits. No D-Bus `.service` file, as an activated daemon wouldn't have `WAYLAND_DISPLAY`. The password hint is acted on when it's offered at all (KeePassXC only offers it as `secret`). The picker is `clipboard.lua` (Super+V in livia.conf): search, Enter copies, Shift+Delete removes, Clear all. The data-control code stays in clip; desk gains it when shot moves over. Next: 0.4 (clip.conf, pause, the primary selection).

## 0.1: Keep the clipboard alive

### Command line

```text
clip                 run the daemon (what dwl starts)
clip -v              print the version
```

The daemon exits 1 if the compositor has no `ext_data_control_manager_v1`. A second daemon exits 1 with a message (from 0.2, when the bus name says so; in 0.1 it can't tell).

### Work

- Bind `ext_data_control_manager_v1` and get a device for the seat. On each `selection` event, collect the offer's types, choose what to keep (the rules above), and read each into memory through a pipe without blocking. Skip it all for a `secret` password hint.
- Keep only the latest copy in 0.1, freed when the next completed read replaces it. A read that fails or times out keeps the previous copy.
- When `selection` arrives with no offer (the source quit or cleared it), create a source, offer the kept types, and set it. Each `send` forks a writer, as shot does, so a slow paster can't block the loop.
- clip's own offers come back as `selection` events. They're recognized by the source clip just set and ignored, so the daemon never reads itself.
- dwl starts `clip` beside bar.

### Checks

- [ ] Copy in deal, close deal, paste in Helium: the text pastes
- [ ] Copy text in page, quit page, paste in deal
- [ ] Copy a file in files, quit files, paste in a new files window: the file is copied, not its path as text
- [ ] Copy in Helium and paste rich text back into Helium while Helium runs: the formatting stays (clip didn't take over)
- [ ] Cut in files and paste: the file moves, and the source disappears (ownership kept)
- [ ] `shot` region to the clipboard, cancel shot's background process, paste the image into Helium
- [ ] A source that never writes (`wl-copy` stopped with `kill -STOP`) doesn't freeze the daemon
- [ ] A copy marked as a password isn't kept after its source quits. `wl-copy` can't set the hint, so a small test client offers `x-kde-passwordManagerHint` with the text

## 0.2: History

### Command line

```text
clip list [-n N]        entries newest first: ID, age, type, a one-line preview
clip get ID             write the entry's main type to stdout
clip copy ID            put the entry on the clipboard (the daemon serves it)
clip delete ID          remove one
clip clear              remove all of them
```

### Work

- Every completed copy becomes an entry: an ID (never reused while the history exists), the time, the kept types and their bytes, the hash for duplicates. Text is stored as is; an image as its bytes and its type.
- On disk in `$XDG_STATE_HOME/clip/`: `index` (one line per entry: ID, time, hash, types and sizes) and `<ID>.<n>` per type. The index is rewritten atomically after each change, and a damaged or unreadable index starts an empty history with the old one kept as `index.bad`. At startup the latest entry becomes what clip keeps alive.
- Limits enforced on every add: count, total bytes, age. The oldest go first. A single entry larger than the total limit isn't stored, but it's still kept alive in memory.
- `org.desk.Clip`: methods `List(u) → a(utss)` (ID, time, type, preview), `Get(u) → ay`, `Copy(u)`, `Delete(u)`, `Clear()`. Signal `Changed()`. The command mode is a thin client. Every command fails with a message and exits 1 when no daemon answers.
- `clip copy` sets clip's own source with every kept type, exactly as when keeping the clipboard alive.
- Previews: the first non-blank line, whitespace collapsed, cut to 200 characters on a character boundary. Files from files show as their names. Images show as `image PNG 1920×1080` from desk's decoder (header only, not the full image).

### Checks

- [ ] Ten copies in a row show in `clip list`, newest first; copying the third again moves it to the top
- [ ] `clip copy` of an older entry pastes in Helium and in deal; it stays after `clip pick`'s process is gone
- [ ] `clip get` of an image entry piped to `view -` shows the screenshot
- [ ] Restarting the daemon keeps the history and keeps the latest copy pasteable
- [ ] Past 200 entries the oldest go; `clip clear` leaves an empty directory
- [ ] The directory is 0700 and the files 0600

## 0.3: The picker (`run --menu`)

Superseded on 2026-12-03: the picker is `clipboard.lua` in callia ([callia-roadmap.md](callia-roadmap.md)), written once callia 1.0 is done, reading the history through `org.desk.Clip`. What follows is kept for the daemon's side (`List`, `Copy`, `Delete`) and the behaviour the picker should have; `run --menu` itself won't be built.

### run's side

```text
run --menu [-p PROMPT] [-q QUERY]
```

- Reads entries from standard input until end of file. Each line is `KEY<TAB>TEXT`: run searches and shows TEXT and prints KEY on Enter. A line without a tab is its own key.
- The catalog (desktop entries, `PATH`) isn't built in menu mode, and Shift+Enter (run the typed command) is off. Matching, ranking (with input order as the tie-break, so newest first holds), colors, scale, `[theme]` and dwl's placement are run's as they are.
- Exit codes: 0 with KEY on Enter, 1 on Escape, 10 with KEY on Shift+Delete (the caller removes it and reopens). Other uses can ignore 10.
- A section in run's README, and checks of its own against the existing list in that README so the launcher's behavior doesn't change.

### clip's side

```text
clip pick            open the picker; the pick goes on the clipboard
```

- Lists the history through the daemon, starts `run --menu -p clip:` with it on standard input, and on 0 calls `Copy`. On 10 it deletes the entry and reopens with the same query (`-q`), so deleting several in a row is quick.
- Multi-line text shows its first line with `⏎` and the line count after it. Images show their label. Files show their names. Nothing is copied, and the clipboard isn't touched, on Escape.
- dwl: Super+V runs `clip pick`.

### Checks

- [ ] Super+V opens the row in run's place, with the history newest first
- [ ] Typing filters as in run; Enter, then Ctrl+V in Helium, pastes the entry
- [ ] Shift+Delete removes the selected entry and leaves the picker open, query kept
- [ ] Escape leaves the clipboard as it was
- [ ] The launcher on Super+D behaves as before (run's README checklist)

## 0.4: Config, pause and the primary selection

### Config

`$XDG_CONFIG_HOME/clip/clip.conf`, written by `desk_write_default` on first start, reloaded live with `DeskWatch`:

```ini
[history]
size = 200
max_total_mib = 64
max_days = 14
images = true

[keep]
# Keep the clipboard alive after its source quits
clipboard = true
# The same for the primary selection (what a middle click pastes)
primary = false
max_entry_mib = 32

[picker]
prompt = clip:
preview_length = 200
```

A bad value or an unknown key is reported with its line and the default kept, as notify does. Lowering a limit trims the history at once.

### Pause

- `clip pause` and `clip resume`, and `Paused` (b) on `org.desk.Clip` with `PropertiesChanged`. While paused nothing is stored. The clipboard is still kept alive, as that copy is in memory only.
- `clip pause` with no argument prints the state. The point is copying a password from a browser extension, which sends no hint.

### The primary selection

With `[keep] primary = true`, the primary selection is read and kept alive the same way when its source quits. It's never added to the history.

### Checks

- [ ] `images = false` stops storing screenshots but still keeps the latest one pasteable
- [ ] Pausing, copying and resuming: the copy isn't in `clip list`
- [ ] `primary = true`: select text in deal, quit deal, middle-click in Helium pastes it
- [ ] Changing `size` to 5 trims the history without a restart

## 1.0

- **Checks on real sources:** Helium (plain text, rich text, an image from "Copy image", a link), deal (Ctrl+Shift+C, a selection), files (copy, cut, several files), page (a passage), shot (a region), `wl-copy` with stdin, `--type` and `--clear`, LibreOffice if installed (its offers are many and large), copying very fast (a loop of 1000 `wl-copy`), a 100 MiB copy (skipped, nothing frozen), dwl restarting under the daemon (clip exits 1, and dwl's startup starts it again).
- **Fuzzing** the inputs that come from elsewhere: the history index, `clip.conf`, `run --menu`'s standard input. Each gets a libFuzzer harness under ASan and UBSan.
- A week as the only clipboard manager, with Super+V in daily use.
- READMEs: clip's (the command line, the config, what's kept and what isn't, the checks), run's menu mode section. Tag `clip-1.0.0`.

## Later, not scheduled

- **A bigger picker.** run's row shows one line per entry and no images. A preview of the selected entry (its full text, a thumbnail for images) needs run to grow a second, taller layout, which is easier once run is on desk's fonts and image code (Phase 3 steps 4 and 5). Until then images are labels.
- **Pinned entries** that never age out (addresses, snippets), if they're missed.
- **Pasting directly** into the focused window after a pick, through `zwp_virtual_keyboard_v1` (dwl would need to create the manager), if pressing Ctrl+V turns out to be a nuisance.
- **A bar module** showing pause, if pausing becomes common.
- **The lock screen.** Whether `lock` should clear the live clipboard on lock is lock's question. clip only has to offer a `Clear` that also clears the live copy.
