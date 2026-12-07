# clip

The clipboard manager. On Wayland the clipboard is a promise: the app that
copied keeps the data, and closing it empties the clipboard. clip reads each
copy as it's made and, when its app quits, offers it again, so it still
pastes. It also keeps a history of what was copied, which callia's
clipboard picker (Super+V) shows.

## Commands

```text
clip                    run the daemon
clip list [-n N]        entries newest first: ID, age, kind, a preview
clip get ID             write the entry to stdout
clip copy ID            put the entry on the clipboard (the daemon serves it)
clip delete ID          remove one
clip clear              remove them all
clip follow             start the daemon if none runs; print "changed N" now
                        and at every change, exiting when the daemon does
clip -v                 print the version
```

callia's `clipboard.lua` runs `clip follow` through `exec.watch`, so the
daemon starts with the session and is started again if it ever quits. The
commands talk to the daemon over the session bus (`org.desk.Clip` on
`/org/desk/Clip`: `List(u) → a(utss)`, `Get(u) → ay`, `Copy(u)`,
`Delete(u)`, `Clear()`, signal `Changed()`), and fail with a message when
it isn't running. A second daemon says one is running and exits 1.

## What's kept

- Text (the first of `text/plain;charset=utf-8`, `UTF8_STRING`,
  `text/plain`, `STRING`, `TEXT`, offered back under all of them), one
  image (`image/png` first), and beside them `text/html`, `text/uri-list`
  and files' `x-special/gnome-copied-files`, so a copied file still pastes
  as a file. App-private types (Chromium's `chromium/x-*`) aren't kept.
- clip doesn't take the clipboard while the app that copied runs: apps
  that check whether they still own it (files' cut, a browser's rich
  paste) keep working. It offers its copy only once the clipboard empties.
- A copy marked by a password manager (`x-kde-passwordManagerHint`, as
  KeePassXC sends) isn't read, kept or stored. Browser extensions don't
  mark theirs.
- The primary selection (a middle click's paste) isn't kept.
- A type over 32 MiB isn't read, and a read that stalls for 2 seconds is
  given up; neither holds the daemon up.

## The history

In `$XDG_STATE_HOME/clip/` (`~/.local/state/clip/`), private (the
directory 0700, its files 0600): `index` and one file per entry's type. The
same copy again moves to the top instead of being added twice. At most 200
entries, 64 MiB in all and 14 days old; the oldest go first. A damaged
index starts a new history and is kept as `index.bad`. The latest copy is
pasteable again after the daemon restarts.

## Building

```sh
make
sudo make install    # /usr/local/bin/clip
```

Needs wayland-client, libsystemd and wayland-protocols, and a compositor
with `ext_data_control_manager_v1` (livia has it).

## Checks

- [x] Copy with `wl-copy`, end it, `wl-paste`: the text pastes (headless)
- [x] Ten copies list newest first; copying the third again moves it up
- [x] Previews: multi-line text with its line count, files by name, a PNG with its size
- [x] `clip copy` of an older entry pastes after its source is gone; `clip get` writes it
- [x] Restarting the daemon keeps the history and the latest copy pasteable
- [x] The directory is 0700 and its files 0600; `clip clear` leaves only the index
- [ ] A source stopped mid-read (`kill -STOP`) doesn't freeze the daemon (not reproduced headless: clip finished reading first)
- [ ] A copy marked as a password isn't kept (needs a client that offers two types)
- [ ] Copy in deal, close deal, paste in Helium
- [ ] Copy a file in files, quit files, paste in a new files window: the file is copied
- [ ] Copy in Helium and paste rich text back while Helium runs: the formatting stays
- [ ] Cut in files and paste: the file moves
- [ ] Super+V, Enter on an older entry, Ctrl+V in Helium pastes it
