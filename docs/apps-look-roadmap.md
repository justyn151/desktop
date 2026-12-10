# The apps' look roadmap

The C apps outside callia (deal, files, view, page, mark, lead, shot, and wall's picker) take the shell's look from the one place: colours, fonts and corners. Split out of the hardening roadmap (step 2) on 2026-12-10: it needs a desk API and a pass through each app's drawing code, more than an afternoon.

## Where it stands (sweep, 2026-12-10)

| App | Colours from the theme | callia's fonts (`[font]`) | Corners (`[style] roundness`) |
|-----|------|------|------|
| deal | yes | its own config | no |
| files | yes | its own config | no |
| page | yes | its own config | no |
| view | yes | no | no |
| mark | yes | no | no |
| shot | yes | no | no |
| lead | no | no | no |
| clip, wall | no window of their own to theme | | |

## Plan

1. **desk_look** in desk: reads callia.conf's `[font]` (sans, mono) and `[style]` (roundness, mode, opacity) once and on change (inotify, as the theme already is), with the same defaults callia uses. One call for an app: `desk_look_load(&look)`; `desk_round(look, radius)` as `style.round`.
2. Each app's fonts: the sans and mono from the look unless its own config names one (deal's terminal font stays its own).
3. Each app's corners: every rounded rectangle through `desk_round`; dots and circles stay as they are, as in callia.
4. lead takes the theme's colours like the rest.
5. Checks: each app screenshotted at roundness 0, 1 and 2, light and dark (`make -C apps/shot`), before and after.
