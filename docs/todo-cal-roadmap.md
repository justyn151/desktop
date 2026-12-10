# todo and cal roadmap

Implementation plan for `todo`, the to-do list, and `cal`, the calendar (projects 28 and 29 in [PLAN.md](../PLAN.md#the-32-projects)), from their shared store to 1.0. Written 2026-12-06. Both are callia apps: Lua windows on the toolkit from callia 0.9 (`Window`, partial rebuilds, the virtualised `Scroll`, `Popup`, the keyboard, the `ui` module), started with `callia app cal` and `callia app todo`, with the store and anything heavy in C on callia's side. The plan for callia is [callia-roadmap.md](callia-roadmap.md); its title bar for apps (0.10) is the one both use.

They come after callia 1.0, its expressive look's foundation (1.2 to 1.5: the Material scheme, variable fonts, shapes and motion, the widget library; decided 2026-12-07) and clip, in the order PLAN gives, so both are built from 1.5's widgets: cal first, then todo, then connected.

## What they are

- **`cal`:** a calendar, mouse first. Month, week and day views, events on them, made and moved by dragging. Its little brother is a panel from the bar's clock: this month and today's agenda.
- **`todo`:** a to-do list. Tasks with a title, optional notes, a due date and time, done or not, grouped into lists and tags.
- **Connected:** tasks with a due date show on the calendar, and ticking one there marks it done in todo, because both read the same files. Reminders for both come as callia's notifications.

## Starting point (2026-12-06)

- callia 0.9's toolkit is in, with Settings as its only app. One-line text fields exist (`DeskText`); multi-line ones don't yet (2.0 lists them), and task notes and event descriptions want them.
- callia is the notification server (0.6), so reminders are a call inside the same process when the shell sends them.
- Nothing parses iCalendar today. Nothing in the desktop keeps dates beyond the clock.

## Decisions

- **One store, in iCalendar files, one item per file** (settles PLAN's storage question). A folder per calendar or list under `$XDG_DATA_HOME/calendars/` (`personal/`, `work/`, `todo/`), each item a `UID.ics` file holding one `VEVENT` or one `VTODO`. This is the vdir layout that vdirsyncer and khal use, so syncing with a phone or a CalDAV server later is vdirsyncer pointed at the same folders, with nothing written for it. One file per item means an edit rewrites one small file (atomically, through desk), two apps never fight over one big file, and a file watch says exactly what changed.
- **A collection holds events, tasks or both.** Its `collection.conf` (desk's INI) gives its name, colour and which it holds. Plain folders with no conf are read with defaults, so a synced folder just shows up.
- **Round trips keep what they don't understand.** The parser keeps every property and parameter it doesn't use, in order, and writes them back unchanged. An event edited in cal and synced back to a phone loses nothing the phone added.
- **The parser is C, on desk** (`-DDESK_ICAL`): line unfolding, escaping, properties and parameters, `VEVENT`, `VTODO`, `VALARM`, `DTSTART`, `DTEND`, `DUE`, `DURATION`, `RRULE`, `RDATE`, `EXDATE`, `RECURRENCE-ID`, `TZID`. A subset of RFC 5545: what phones and Thunderbird actually write. Fuzzed like every other parser here.
- **Times:** all-day dates, floating local times (what cal writes by default), UTC, and `TZID` resolved through `/usr/share/zoneinfo` with desk reading the tzfile itself, not through `setenv("TZ")`. `VTIMEZONE` blocks in files are kept but the zoneinfo database wins.
- **Recurrence is expanded in C, lazily.** `RRULE` with `FREQ` (daily, weekly, monthly, yearly), `INTERVAL`, `COUNT`, `UNTIL`, `BYDAY` (with ordinals: the second Tuesday), `BYMONTHDAY`, `BYMONTH`, `BYSETPOS`, `WKST`; plus `EXDATE` and overridden instances (`RECURRENCE-ID`). Only the range on screen is expanded, so a daily event with no end costs nothing.
- **The store is a callia service, `calendar`.** It reads the folders, watches them, expands recurrences for a range and writes items back. Both apps and the shell's panel bind to it as they bind to `audio` or `network`, so a change in one shows in the others at once, through the file watch.
- **Reminders belong to the shell, not to the apps.** The apps aren't always open. The shell's `calendar` service keeps a timerfd for the next `VALARM` across every collection and sends the notification itself, with Snooze and Done (for a task) as actions. Missed alarms from while the machine was off are shown once at start, folded into one card if there are many.
- **GUI, not terminal** (settles PLAN's question for todo): both are callia apps. todo gets a small command mode for scripts and keys (`todo add`), not a TUI.
- **Week starts Monday**, 24-hour clock, both from `callia.conf`'s `[calendar]` and editable in Settings.

## The store, first (before cal 0.1)

- `desk_ical_*`: parse a file into items, write one back with unknown properties kept, unfold and fold lines at 75 octets.
- The tzfile reader and local/UTC/zone conversions.
- Recurrence expansion over a range, with exceptions and overrides.
- callia's `calendar` service: collections, `calendar.range(from, to)` returning instances (events and due tasks) sorted, `calendar.tasks(filter)`, `calendar.save(item)`, `calendar.delete(item)`, watches.
- `make check`: a corpus of `.ics` files from Google Calendar, Apple, Thunderbird and Proton exports, round-tripped byte for byte where nothing changed; recurrence results checked against python-dateutil's `rrule` for a few hundred rules.

Done when the corpus round-trips and every recurrence matches.

- Done (2026-12-10), the parser, zones and recurrence: `-DDESK_ICAL` in desk (see desk/README.md). Checked by `make -C desk check`: the corpus round-trips byte for byte, 283 random rules match python-dateutil (DTSTART counted as the first instance, as RFC 5545 has it; rules where dateutil and the RFC disagree about COUNT are left out), 22 860 zone offsets and wall-to-UTC conversions match Python's zoneinfo (gaps and overlaps included), and 2.4 million fuzz rounds under ASan and UBSan found one thing, fixed (a fold after a blank line). The corpus is hand-made in each app's shape, not real exports; folds other than at 75 octets (Thunderbird's own) round-trip by content, not byte for byte. The `calendar` service is in callia too (`calendar.c`, 2026-12-10): collections and their `collection.conf`, `calendar.range`, `.tasks`, `.item`, `.save`, `.done`, `.delete`, inotify on the folders (a file vdirsyncer writes shows within 0.15 s), only changed files parsed again, overrides in place of their instances. Checked on the corpus in a snapshot (a Thunderbird task edited keeps its `TZID`, `VALARM` and `X-MOZ-*`) and headless on livia (a file added and removed from outside). Left for later milestones: reminders (cal 0.6), editing one instance of a series (cal 0.3: `RECURRENCE-ID`, `EXDATE`, split with `UNTIL`).

## cal 0.1: Month view

- `apps/cal.lua`: a `Window` with the month as a grid of days, events as coloured chips (all-day ones as bars across days), "+3 more" when a day overflows, today marked.
- Previous, next and Today in the title bar (callia 0.10's `TitleBar` content); the mouse wheel moves by month.
- A sidebar of collections with their colours, each one shown or hidden.
- Clicking an event opens a popup with its details; read-only in this version.
- A launcher entry (`callia-cal.desktop`), and `text/calendar` opens a file read-only in cal.

- Done (2026-12-10): `apps/cal.lua`. The month at the window's size: chips with the time and a dot of the collection's colour, all-day and multi-day events as bars drawn whole from their first day in each week (slots kept per week, so a bar lines up and the chips under it stay in line), "+N more" opening the day in a side sheet; today in the primary colour, the other months' days shaded. Previous, Today and Next in the window's header (callia apps have no title-bar content of their own: livia draws the title bar, so the header is the app's), the wheel and Left/Right/Page Up/Down by month, T or Home. A sidebar with today's agenda (the current event in the primary colour) and the collections as coloured checkboxes. An event's details in a side sheet (`ui.sheet`): when, its repeat in words, place, notes, tags, calendar. `callia-cal.desktop` with `MimeType=text/calendar`; `callia app cal FILE` shows the file alone at its first event (`calendar.file`, and apps now get `callia.args`). `[calendar] week_start`, `clock`. Checked headless on livia: the month, a bar's sheet, a day's "+5 more", a collection hidden, the next month, a Google export opened. Not yet: Settings rows for `[calendar]`, hiding kept between runs (it lasts while cal runs).

## cal 0.2: Week and day views, and editing

- Week and day views: a time grid with an all-day row on top, the current time as a line, overlapping events side by side.
- Switching views in the title bar (a segmented choice); keys `m`, `w`, `d`, `t` (today), arrows to move.
- Making an event: drag across the time grid, or double-click a day; a popup asks for the title, with more fields behind it (place, notes, collection, alarm).
- Moving and resizing by dragging, snapped to 15 minutes; Ctrl+Z undoes the last change.
- Deleting with the Delete key or the popup, with an undo card.

- Done (2026-12-10): week and day views in `apps/cal.lua`. One day anchors all three views (`cal.day`), the segmented Month/Week/Day in the header and M, W, D. The hours in a `Scroll` (48 px an hour, opened at the morning through `callia.show`), the all-day row above them sharing the month's bar slots, today's column tinted, the time now as a line that moves with the minute. Overlapping events as columns within their cluster. Making: dragging across a day's hours (a preview with its times), a double-click on an hour (an hour there), on the all-day row (all day) or on a month's day (09:00 to 10:00); a sheet asks the title (focused; Return saves), all day, place, notes, calendar. Moving by dragging an event (days across in the week view too), its foot for the length, both snapped to 15 minutes; a click without moving opens it. The sheet for an existing event edits title, place, notes and calendar, with Delete. Undo: Ctrl+Z through the last 50 changes (made, moved, resized, renamed, moved between calendars, deleted), and the delete card's Undo. Checked headless on livia: week and day views, making by drag and title, moving to another day, resizing, undo, the sheet, Delete. Left: a repeating event moves as a whole series until cal 0.3's "this one, or all"; times can't be typed (dragging only); cursors for resizing and crossing hours (callia has default, pointer, text, grab, not-allowed).

## cal 0.3: Repeating events

- The repeat field: daily, weekdays, weekly on chosen days, monthly (same date or the same weekday), yearly, custom (the `RRULE` options above), ending never, on a date or after N times.
- Editing one instance of a repeating event asks: this one, this and following, or all. This one writes an override (`RECURRENCE-ID`); this and following splits the series with `UNTIL`.
- Deleting one instance adds an `EXDATE`.

- Done (2026-12-10): in `apps/cal.lua` and the service. The repeat row in both sheets: doesn't repeat, every day, every weekday, every week on its day, every month on its date or on its nth (or last) weekday, every year, or a custom `RRULE` typed in; ending forever, after N times (a stepper) or until a date (a date picker). Moving, resizing, renaming, a new place or notes, and deleting a repeating event ask "This event / This and the ones after it / All of them". This one: an override with `RECURRENCE-ID`, made from the master in the master's form (`calendar.save{instance}`), or an `EXDATE` that drops any override (`calendar.exclude`). This and following: `calendar.split` copies the file whole under a new UID from the occurrence on (its `TZID`, `VTIMEZONE`, attendees, alarms, `X-` properties and later overrides go with it; a `COUNT` becomes what's left) and ends the old rule with `UNTIL` one second before (the day before for all-day). All: the series moved by as much as the occurrence was. Range items carry `instance` and `override`. Undo for all of them puts the touched files back as they were (`calendar.raw`, `.write_raw`), Ctrl+Z or the delete card. Checked on the Google stand-up (`TZID=Europe/Berlin`, attendees, an override, `EXDATE`s) and the Gym series headless and in a snapshot: one moved, split moved, one excluded, undo, a weekly rule with `COUNT=10` made from the sheet. Left: picking the days of a weekly rule (one day, or weekdays, or custom); the calendar and repeat of a series change it whole without asking; changing an override's own rule isn't offered.

## cal 0.4: The clock panel

- `calendar.lua`, a callia component: clicking the bar's clock opens a panel with the month and today's and tomorrow's agenda (events and due tasks). Clicking a day or an item opens cal there.
- The bar's clock can show the next event (`[bar] next_event`), off by default.

- Done (2026-12-10): `shell/calendar.lua`, centred under the clock (it drops from the bar; the corner grow of the side panels doesn't fit a centred card). The month with dots per day (up to three, the calendars' colours, events across all their days and tasks by due date), arrows and the wheel over it; the header's date goes back to today. Today and Tomorrow's agenda (all day and due-without-time first; the event on now tinted, past ones faded), or a picked day's; a second click on the day, Return, or a click on an event runs `callia app cal YYYY-MM-DD` (cal takes a day as its argument and opens its day view there), a task opens todo. Left/Right move the day. The bar's clock click opens it (it used to show the date; `[bar] date` still does always), its hover card closes and stays away until the pointer leaves, and loses its month. `[bar] next_event`: "Stand-up in 12 min", "Meeting 12 12:00", "… now". `ui.only` and the bar close the other panels. Checked headless on livia with the whole shell: the panel, a day picked (an event and a task due), cal opening at a day, next_event. Found: a widget's click handler can keep the values it was built with past a rebuild, so the day reads the state when clicked.

## todo 0.1: Lists and tasks

- `apps/todo.lua`: lists in a sidebar (each a task collection), the tasks of the chosen one in a `Scroll`, a field at the top to add one (Return adds and keeps the field).
- Ticking a task marks it done (`STATUS:COMPLETED`, `COMPLETED` with the time); done tasks fold under "Done" and can be cleared.
- Renaming in place, dragging to reorder (kept in `X-DESK-ORDER`, an extension property other apps ignore) and to move between lists.
- Notes on a task in a side pane, once callia has multi-line fields; until then, one line.

- Done (2026-12-10): `apps/todo.lua`. Lists in the sidebar (task-only collections first, then calendars that also take tasks), each with how many are left, and New list (`calendar.collection`, a folder and its `collection.conf`); an empty store offers to make "Tasks". The add field keeps its place and focus after Return. Ticking a task writes `STATUS:COMPLETED`, `COMPLETED` and `PERCENT-COMPLETE`; done ones fold under "Done · N" with Clear, which asks with a second click and offers Undo. Renaming in place: the selected task's title becomes an `Input` (Return saves). A pane beside the list holds the notes (one line), the list as chips, Done and Delete with Undo (the task saved back under its uid). Dragging by a handle: the other rows slide aside by the row pitch while it moves, Escape drops it back, a drop orders the list (only changed `X-DESK-ORDER`s are written), and a drop on another list in the sidebar moves it there. `callia-todo.desktop`. Checked headless on livia: add, tick, reorder, move to another list, rename, delete and Undo, Clear, New list. Note: `callia.bounds` gives nothing for an app's widgets, so the drag works from the row pitch and the sidebar's known places.

## todo 0.2: Dates, priority and tags

- A due date and optional time, typed in plain words in the add field (`buy milk tomorrow 17:00`, `report fri`, `#work`), parsed in C, the parsed part highlighted as you type so it's clear what it took.
- Smart lists at the top: Today, Upcoming (the next 7 days), Overdue, All.
- Priority (`PRIORITY`, three levels), tags (`CATEGORIES`), and subtasks (`RELATED-TO`), one level deep.
- Sorting by due date, priority or by hand.

- Done (2026-12-10): the parser is `desk_task_parse` in desk (`-DDESK_ICAL`), as `calendar.parse` in callia: dates (today, tomorrow, tonight, weekdays and "next" ones, next week/month, the weekend, in N days/weeks/months/hours/min, 15 dec, dec 15th, 15/12[/yy], ISO), times (17:00, 5pm, 5.30pm, at 9, noon, midnight), priority (!!! !! ! or p1 p2 p3 as PRIORITY 1, 5, 9), tags (#word); a time alone is today's or tomorrow's once past. `make -C desk check` has 37 cases as of a fixed Thursday in UTC and 200 000 random lines under ASan/UBSan. Short weekdays that are words (sun, sat, wed) need their full names. The add field shows what it took as chips under it (when, priority, tags, the title left), not highlighted inside the field: callia's `Input` draws one colour. Smart lists Today, Upcoming (the 7 days after today), Overdue (red count), All, across every list; adding in Today dates it today, the others add to the first list. Rows: when (Today, Tomorrow, a weekday this week, 15 Dec), tags, subtasks done/all, the list (in smart lists), notes, a flag (high filled). The pane: due typed in words or chips, × clears; priority as a segmented None/Low/Medium/High; tags as input chips and a field; subtasks (`RELATED-TO`, `calendar.save{parent}`) with their own boxes and a field that stays focused; moving a task or deleting it takes its subtasks. Sorting by hand (drag), due date or priority (`todo.sort`); the smart lists by due or priority. Checked headless: typing and the preview, the file written (`DUE`, `PRIORITY:5`, `CATEGORIES`), subtasks, Upcoming, adding in Today, the priority sort, dragging with subtasks in the list.

## todo 0.3: Repeating tasks and the command line

- A repeating task (`RRULE` on a `VTODO`): ticking it moves its due date to the next one and keeps it open, the way phones do.
- The command mode for scripts and keys: `todo add TEXT` (the same plain-word parsing), `todo list [LIST]`, `todo done ID`. It writes the files directly; the apps see it through the watch.
- A quick-add popup on a shortcut (`callia msg todo add`), a field that closes on Return.

- Done (2026-12-10): repeating tasks: the parser reads daily, weekly, monthly, yearly, every [N|other] day/week/month/year, every weekday, every mon (sat and sun too after "every"), and with no date the task is due at the first (today, or that weekday); `calendar.done` (and `callia todo done`) on a task with an `RRULE` moves `DUE` and `DTSTART` to the next occurrence (`desk_ical_expand`), keeps it open, takes one off a `COUNT`; the last one is done. todo: a repeat icon on the row, a Repeat field in the pane (typed in words, × clears), the preview's chip, and a card "next Wednesday" with Undo (`calendar.raw`/`write_raw`). The command line is `callia todo add [-l LIST] TEXT...`, `list [LIST]`, `done ID` (a unique start of the UID), in C in calendar.c on the same store without Lua or a display, rather than a `todo` binary. Quick add is `shell/todo.lua` (`callia msg todo add [LIST]`), Super+Shift+T in livia.conf: the field, the chips, the lists as chips (Tab moves), Return adds and a snackbar says where. Checked: 9 more parser cases, the CLI on the test store (add, -l, an unknown list, list, done moving a repeat, an unknown ID), and headless on livia: quick add typed, Tab to Errands, Return; ticking "water plants every 3 days" moved Sunday to Wednesday.

## Connected (cal 0.5, todo 0.4)

- Tasks with a due date show in cal: in the all-day row when they have no time, at their time when they do, with a checkbox. Ticking one there marks it done in the store; todo shows it done at once.
- Dragging a task in cal moves its due date.
- Each collection says whether its tasks show in cal; the sidebar's toggles hide them like events.
- The clock panel's agenda already shows both (cal 0.4).

- Done (2026-12-10): tasks come through `calendar.range` at their `DUE`, once (a repeating task isn't expanded: it's where it's due now, and ticking moves it on). In cal: a chip in the all-day row and the month's day for a date, a short block in the hours for a time (no resizing), each with a round tick box in its list's colour; ticking writes through `calendar.done` with Ctrl+Z; dragging a timed one moves `DUE` by the days and minutes dragged, with undo; the sheet has Done/Not done and Open in Tasks. Per collection: the sidebar's toggles already hide a list's tasks with its events (task-only lists are listed there too); "Tasks with a date" (`cal.tasks`) hides them all, rather than a key per collection.conf. todo shows the change at once through the watch. Checked headless: the week and month views with tasks (all day, timed, done), ticking and undoing one, dragging a 12:30 task to 13:30. Left: dragging all-day tasks (and all-day events) between days, as nothing in the all-day row drags yet.

## Reminders (cal 0.6, todo 0.5)

- Alarms on events and tasks (`VALARM`, relative to the start or due time, or at a set time), chosen from a short list (at the time, 5, 15, 30 minutes, 1 hour, 1 day before) or typed.
- The shell's `calendar` service sends them through callia's own notification server, with Snooze (10 minutes, written back as a new alarm) and Open; a task's card has Done.
- A default alarm per collection in its conf.
- Missed alarms at start, folded into one card.

- Done (2026-12-10): `notifications_post` gives callia's notification server cards from inside callia, whose actions come back to a callback rather than over D-Bus. The shell's `calendar` service runs the reminders: each relative `VALARM` (to the start or, with `RELATED=END`, the end; per instance for repeating events, overrides counted), an absolute one once, and a collection's `alarm = N` in its conf for timed items with none of their own. What's been sent is one time in `$XDG_STATE_HOME/callia/reminders`; everything due after it and by now goes out, and the next is planned on callia's loop (looked at again within 6 hours, and on any change to the files). Missed ones from up to a week back are one card at start ("3 reminders missed") when there's more than one. Cards: Open (a click: `callia app cal DAY`, or todo), Snooze 10 min (an absolute `VALARM` with `X-DESK-SNOOZE`, removed once it has gone off), Done for a task (a repeating one moves on). `alarms` on items (minutes before), saved whole. The picker, `lib/reminders.lua`: at the time, 5, 15, 30 min, 1 hour, 1 day, or typed ("2 hours", "3 days"); for all-day items that day at 9:00, the day before, 2 days, a week. In cal's new and event sheets and todo's pane (for a task with a due date); a bell in a task's line. Checked headless: two missed alarms folded, one ten minutes ahead, a task's alarm firing on time; Done, Snooze (and the snooze firing and being removed) and Open from the cards; the pickers in both apps writing `TRIGGER:-PT15M` and `TRIGGER:PT9H`. Left: setting a collection's default from the apps (it's the conf key, or `calendar.collection { alarm = }`); typed absolute times.

## 1.0 (each)

- A week of daily use for cal with a synced calendar in the folders (vdirsyncer by hand), and a week for todo as the only to-do list.
- Fuzzing the iCalendar parser, the recurrence expansion and the plain-word date parser under ASan and UBSan, a few hours each.
- Failure checks: an unreadable file is listed with its error and skipped, never dropped; a file changed on disk while open in a popup asks before overwriting; a collection folder removed while open.
- README, tags `cal-1.0.0` and `todo-1.0.0`.

- Done so far (2026-12-10): the failure checks. A file that can't be read (it doesn't parse, can't be opened, or is over 8 MB) is listed in `calendar.problems` with why, and shown at the top of cal's sidebar and under todo's lists, opening to each file and its error; it's never written or removed, and its items come back once it's fixed. A write to an item whose file changed on disk since it was read is refused and the files are read again; the apps ask in a toast ("It changed elsewhere, so it's been read again", Write anyway), and writing anyway applies the change to the new copy, so the outside change is kept. A card's Done or Snooze acts on the file as it is now. A collection removed while open: its items and list go, todo falls back to the first list and an open task's pane closes; writing to one that's gone is refused. Checked headless: a broken file listed in both apps, a sync's change raced by a save (refused, then written onto the synced copy), the Work folder removed while todo was open. Fuzzing: `make -C desk soak HOURS=3` runs the iCalendar parser with the recurrences, then the plain-word parser, for that long each under ASan and UBSan, a new seed each pass (`ical tasks SEED ROUNDS` is new). Left for the user: the soak itself (hours), the week of use for each, and the tags.

## Later, not scheduled

- Syncing from inside the desktop: a Settings page that writes vdirsyncer's config and runs it on a timer, or a CalDAV client of our own if vdirsyncer becomes the weak part.
- Invitations (`ATTENDEE`, `METHOD:REQUEST`, replying), which need mail.
- A year view, and a search across every collection.
- Time blocking: dragging a task from todo onto cal's week view to plan when to do it.
- Notes linked to events and tasks once `note` exists ([note-roadmap.md](note-roadmap.md)): an event's notes as a note in the vault.

## Open questions

- Whether a task done long ago is kept forever, archived to another folder after a while, or deleted when cleared (clearing deletes, for now).
- Whether the clock panel (cal 0.4) should come before cal 0.2, as the part used most often.
- How timezones are shown when travelling: everything in the machine's zone (now) or an event's own zone beside it.
