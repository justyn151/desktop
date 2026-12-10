#!/bin/sh
# livia's checks, headless: check.sh LIVIA PROBE
# Runs livia on wlroots' headless backend with pixman, drives it through
# probe's virtual keyboard and pointer, and reads what probe's windows saw.
# Nothing touches the running session: its own runtime and config dirs.
set -u
LIVIA=$(realpath "$1")
PROBE=$(realpath "$2")
XPROBE=${3:+$(realpath "$3")}
D=$(mktemp -d "${TMPDIR:-/tmp}/livia-check.XXXXXX")
failures=0
pids=

cleanup() {
    exec 3>&- 2>/dev/null
    for pid in $pids; do kill "$pid" 2>/dev/null; done
    wait 2>/dev/null
    if [ "$failures" -eq 0 ]; then rm -rf "$D"; else echo "logs kept in $D"; fi
}
trap cleanup EXIT

pass() { echo "ok   $1"; }
fail() { echo "FAIL $1"; failures=$((failures + 1)); }

# wait_for FILE PATTERN [TENTHS]: until a line of FILE matches.
wait_for() {
    n=0
    while [ "$n" -lt "${3:-50}" ]; do
        grep -q -- "$2" "$1" 2>/dev/null && return 0
        sleep 0.1
        n=$((n + 1))
    done
    return 1
}

check() { # check NAME FILE PATTERN
    if wait_for "$2" "$3"; then pass "$1"; else fail "$1 ($2: no '$3')"; fi
}

check_not() { # check_not NAME FILE PATTERN, after a moment
    sleep 0.3
    if grep -q -- "$3" "$2" 2>/dev/null; then fail "$1 ($2 has '$3')"; else pass "$1"; fi
}

unset WAYLAND_DISPLAY DISPLAY WAYLAND_SOCKET
export XDG_RUNTIME_DIR="$D/run" XDG_CONFIG_HOME="$D/config" XDG_STATE_HOME="$D/state" XDG_CACHE_HOME="$D/cache"
export WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:abort_on_error=0}"
mkdir -m 700 "$D/run"

# First start: the defaults are written, and SIGTERM ends livia cleanly.
"$LIVIA" > "$D/first.log" 2>&1 &
first=$!
wait_for "$D/first.log" "running on" || fail "first start"
if cmp -s "$D/config/livia/livia.conf" "$(dirname "$0")/../livia.conf"; then
    pass "the defaults written on first start"
    if grep -q 'livia.conf:[0-9]' "$D/first.log"; then fail "the defaults have no mistakes"; else pass "the defaults have no mistakes"; fi
else
    fail "the defaults written on first start"
fi
kill -TERM "$first"
n=0
while kill -0 "$first" 2>/dev/null && [ "$n" -lt 100 ]; do sleep 0.1; n=$((n + 1)); done
if kill -0 "$first" 2>/dev/null; then fail "SIGTERM ends livia"; kill -KILL "$first"; fi
wait "$first"
status=$?
[ "$status" -eq 0 ] && pass "SIGTERM: exit 0" || fail "SIGTERM: exit $status"

# The run the checks use, with keys of its own.
CONF="$D/config/livia/livia.conf"
cat > "$CONF" <<EOF
[keys]
super+q = close
super+shift+q = quit
EOF
"$LIVIA" > "$D/livia.log" 2>&1 &
livia=$!
pids="$livia"
wait_for "$D/livia.log" "running on" || { fail "livia started"; exit 1; }
export WAYLAND_DISPLAY=$(sed -n 's/.*running on //p' "$D/livia.log")

echo "-- 0.1"
# The input first: the seat has no keyboard until it makes one.
mkfifo "$D/input"
"$PROBE" input < "$D/input" > "$D/input.log" 2>&1 &
pids="$pids $!"
exec 3> "$D/input"
send() { echo "$1" >&3; wait_for "$D/input.log" "ok $1" || fail "probe input: $1"; }
wait_for "$D/input.log" "input output" || { fail "probe input started"; exit 1; }
set -- $(grep -m1 'input output' "$D/input.log")
W=$3 H=$4
cx=$((W / 2)) cy=$((H / 2))

"$PROBE" window A 600 400 > "$D/A.log" 2>&1 &
pids="$pids $!"
check "a new window is focused" "$D/A.log" "A focus"
check "and activated" "$D/A.log" "A configure .* activated"

"$PROBE" window B 200 150 > "$D/B.log" 2>&1 &
pids="$pids $!"
check "a second window takes focus" "$D/B.log" "B focus"
check "from the first" "$D/A.log" "A unfocus"

# B (200x150) is centred over A (600x400): A's corner is A's alone.
send "move $((cx - 250)) $((cy - 150))"
send "click left"
check "clicking a window focuses it" "$D/A.log" "A button 272 pressed"
check "the click focused A" "$D/A.log" "A focus"
check "and took it from B" "$D/B.log" "B unfocus"
send "move $cx $cy"
send "click left"
check_not "the click raised A over B" "$D/B.log" "B button"
send "key a"
check "typing goes to the focused window" "$D/A.log" "A key 30 pressed"

send "key super+q"
check "super+q closes the focused window" "$D/A.log" "A close"
check_not "the binding's key isn't sent on" "$D/A.log" "A key 16"
# B was focused, then A: the keyboard and activation coming back to B is a second time.
n=0
while [ "$(grep -c 'B focus' "$D/B.log")" -lt 2 ] && [ "$n" -lt 50 ]; do sleep 0.1; n=$((n + 1)); done
if [ "$(grep -c 'B focus' "$D/B.log")" -ge 2 ] && grep 'B configure' "$D/B.log" | tail -1 | grep -q activated; then
    pass "focus goes back to the window before"
else
    fail "focus goes back to the window before"
fi

# Saving the config: super+q is unbound, super+x closes, one line is wrong.
cat > "$CONF.new" <<EOF
[keys]
super+x = close
super+shift+q = quit
super+nosuchkey = close
super+return = spawn touch "$D/spawned"
EOF
mv "$CONF.new" "$CONF"
check "a bad line is reported with its number" "$D/livia.log" "livia.conf:4: no key is called 'nosuchkey'"
send "key super+q"
check "an unbound key goes to the window" "$D/B.log" "B key 16 pressed"
send "key super+x"
check "a key bound on save works" "$D/B.log" "B close"
send "key super+Return"
if wait_for "$D/spawned" "" 30 || [ -e "$D/spawned" ]; then pass "spawn runs a command"; else fail "spawn runs a command"; fi

send "key super+shift+q"
n=0
while kill -0 "$livia" 2>/dev/null && [ "$n" -lt 100 ]; do sleep 0.1; n=$((n + 1)); done
if kill -0 "$livia" 2>/dev/null; then fail "super+shift+q quits"; kill -KILL "$livia"; fi
wait "$livia"
status=$?
pids=
[ "$status" -eq 0 ] && pass "quit: exit 0" || fail "quit: exit $status"
exec 3>&-

# 0.2: floating. A livia of its own, with every key the checks use.
echo "-- 0.2"
unset WAYLAND_DISPLAY
cat > "$CONF" <<EOF
[keys]
super+q = close
super+shift+q = quit
super+f = fullscreen
super+shift+f = maximize
super+t = always-on-top
super+s = sticky
super+1 = view 1
super+2 = view 2
super+shift+2 = tag 2
super+5 = view 5
super+6 = view 6
super+shift+6 = tag 6
super+7 = view 7
super+8 = view 8
super = spawn touch "$D/tapped"
super+space = toggle-mode
super+shift+space = toggle-floating
super+o = toggle-split
super+shift+h = swap left
super+shift+g = toggle-gaps

super+h = focus left
super+l = focus right
super+shift+l = swap right
super+left = snap left
super+right = snap right
super+up = snap up
super+down = snap down
super+m = minimize
super+shift+m = restore

[rule]
app_id = FR
floating = true
EOF
"$LIVIA" > "$D/livia2.log" 2>&1 &
livia=$!
pids="$livia"
wait_for "$D/livia2.log" "running on" || { fail "livia started again"; exit 1; }
export WAYLAND_DISPLAY=$(sed -n 's/.*running on //p' "$D/livia2.log")
mkfifo "$D/input2"
"$PROBE" input < "$D/input2" > "$D/input2.log" 2>&1 &
pids="$pids $!"
exec 3> "$D/input2"
send() { echo "$1" >&3; wait_for "$D/input2.log" "ok $1" || fail "probe input: $1"; }
wait_for "$D/input2.log" "input output" || { fail "probe input started again"; exit 1; }

# What a log has after line N, waited for: checks on what came since a mark.
mark() { wc -l < "$1" 2>/dev/null || echo 0; }
since() { # since FILE N PATTERN
    n=0
    while [ "$n" -lt 50 ]; do
        tail -n "+$(($2 + 1))" "$1" 2>/dev/null | grep -q -- "$3" && return 0
        sleep 0.1
        n=$((n + 1))
    done
    return 1
}
check_since() { # check_since NAME FILE N PATTERN
    if since "$2" "$3" "$4"; then pass "$1"; else fail "$1 ($2: nothing like '$4' after line $3)"; fi
}
none_since() { # none_since NAME FILE N PATTERN, after a moment
    sleep 0.3
    if tail -n "+$(($3 + 1))" "$2" | grep -q -- "$4"; then fail "$1 ($2 has '$4')"; else pass "$1"; fi
}
# check_hit NAME LOG WINDOW X Y PX PY: the pointer, moved off and back onto
# X,Y, enters WINDOW at PX,PY of its own: where the window really is.
OFF="1 1" # Where the pointer goes off a window first: on nothing, or another window.
check_hit() {
    m=$(mark "$2")
    send "move $OFF"
    send "move $4 $5"
    if since "$2" "$m" "$3 pointer $6 $7"; then pass "$1"; else fail "$1 ($3 not entered at $6,$7 from $4,$5)"; fi
}
drag() { # drag BUTTON X Y X2 Y2, with super held
    send "down super"; send "move $2 $3"; send "press $1"; send "move $4 $5"; send "release $1"; send "up super"
}

# C: 400x300, at least 200x150, centred: 440,210 to 840,510.
"$PROBE" window C 400 300 200 150 > "$D/C.log" 2>&1 &
pids="$pids $!"
wait_for "$D/C.log" "C focus" || fail "C opened"
m=$(mark "$D/C.log")
drag left 450 220 350 170
check_hit "mod + left drag moves a window" "$D/C.log" C 350 170 10 10
none_since "the drag's clicks aren't the window's" "$D/C.log" "$m" "C button"
# At 340,160 now. From its bottom-right quarter, + 100 + 80.
m=$(mark "$D/C.log")
drag right 730 450 830 530
check_since "mod + right drag resizes from the nearest corner" "$D/C.log" "$m" "C configure 500 380"
m=$(mark "$D/C.log")
drag right 830 530 430 230
check_since "resizing stops at the window's minimum" "$D/C.log" "$m" "C configure 200 150"
# 200x150 at 340,160. From the top-left corner, - 100 - 50: the bottom-right stays.
m=$(mark "$D/C.log")
drag right 345 165 245 115
check_since "resizing from the top-left" "$D/C.log" "$m" "C configure 300 200"
check_hit "keeps the bottom-right corner where it was" "$D/C.log" C 250 120 10 10

m=$(mark "$D/C.log")
send "key super+shift+f"
check_since "maximize" "$D/C.log" "$m" "C configure $W $H activated maximized$"
send "key super+f"
check_since "then fullscreen" "$D/C.log" "$m" "C configure $W $H activated fullscreen$"
send "key super+f"
check_since "out of fullscreen, still maximized" "$D/C.log" "$m" "C configure $W $H activated maximized$"
send "key super+shift+f"
check_since "out of both: the size before" "$D/C.log" "$m" "C configure 300 200 activated$"
check_hit "and the place before" "$D/C.log" C 250 120 10 10

send "key super+q"
wait_for "$D/C.log" "C gone" || fail "C closed"
if grep -q '^240 110 300 200 C$' "$D/state/livia/places" 2>/dev/null; then
    pass "a closed window's place is kept"
else
    fail "a closed window's place is kept"
fi
"$PROBE" window C 400 300 > "$D/C2.log" 2>&1 &
pids="$pids $!"
check "an app opens at its last size" "$D/C2.log" "C configure 300 200 activated"
check_hit "and its last place" "$D/C2.log" C 250 120 10 10

# An app's own title bar: F asks to be moved when pressed.
"$PROBE" window F 200 100 move > "$D/F.log" 2>&1 &
pids="$pids $!"
wait_for "$D/F.log" "F focus" || fail "F opened"
send "move 560 320"; send "press left"; send "move 460 270"; send "release left"
check_hit "a window's own title bar moves it" "$D/F.log" F 460 270 20 10
send "key super+q"
wait_for "$D/F.log" "F gone" || fail "F closed"

# Tags: D on tag 2 leaves tag 1; C, focused before it, has the keyboard back.
"$PROBE" window D 200 150 > "$D/D.log" 2>&1 &
pids="$pids $!"
wait_for "$D/D.log" "D focus" || fail "D opened"
mc=$(mark "$D/C2.log") md=$(mark "$D/D.log")
send "key super+shift+2"
check_since "a window sent to another tag leaves" "$D/D.log" "$md" "D unfocus"
check_since "and the window before has the focus" "$D/C2.log" "$mc" "C focus"
mc=$(mark "$D/C2.log") md=$(mark "$D/D.log")
send "key super+2"
check_since "showing the tag shows it, focused" "$D/D.log" "$md" "D focus"
check_since "and hides the others" "$D/C2.log" "$mc" "C unfocus"
check_hit "the other tag's window can't be clicked" "$D/D.log" D 640 360 100 75
mc=$(mark "$D/C2.log")
send "key super+1"
check_since "back to tag 1" "$D/C2.log" "$mc" "C focus"

# Sticky: C stays on screen, and focused, on tag 2.
send "key super+s"
mc=$(mark "$D/C2.log")
send "key super+2"
none_since "a sticky window stays focused on another tag" "$D/C2.log" "$mc" "C unfocus"
check_hit "and on screen" "$D/C2.log" C 250 120 10 10
send "key super+s"
send "key super+1"

# Always on top: E opens over C's place, focused, but C stays above it.
send "key super+t"
"$PROBE" window E 800 600 > "$D/E.log" 2>&1 &
pids="$pids $!"
wait_for "$D/E.log" "E focus" || fail "E opened"
check_hit "an always-on-top window stays over a newer one" "$D/C2.log" C 250 120 10 10
send "click left"
check_hit "and over one that's clicked" "$D/C2.log" C 250 120 10 10
send "move 1000 600"; send "click left"
wait_for "$D/E.log" "E focus" || true
send "key super+t"

# Directions: C (centre 390,210) is left of E (centre 640,360).
mc=$(mark "$D/C2.log") me=$(mark "$D/E.log")
send "key super+l"
send "key super+h"
check_since "focus left" "$D/C2.log" "$mc" "C focus"
send "key super+l"
check_since "focus right" "$D/E.log" "$me" "E focus"
send "key super+h"
mc=$(mark "$D/C2.log") me=$(mark "$D/E.log")
send "key super+shift+l"
check_since "swap: one takes the other's size" "$D/C2.log" "$mc" "C configure 800 600"
check_since "and the other this one's" "$D/E.log" "$me" "E configure 300 200"

# 0.3: snapping. C, focused, and E away first.
send "key super+q"
wait_for "$D/C2.log" "C gone" || fail "C closed"
send "key super+q"
wait_for "$D/E.log" "E gone" || fail "E closed"
echo "-- 0.3"

# G: 400x300, centred: 440,210.
"$PROBE" window G 400 300 > "$D/G.log" 2>&1 &
pids="$pids $!"
wait_for "$D/G.log" "G focus" || fail "G opened"
OFF="1279 719"
m=$(mark "$D/G.log")
send "down super"; send "move 450 220"; send "press left"; send "move 300 300"; send "move 2 360"
none_since "dragged to the left edge, it isn't snapped before the release" "$D/G.log" "$m" "G configure 640"
send "release left"; send "up super"
check_since "then it snaps to the left half" "$D/G.log" "$m" "G configure 640 720 activated$"
check_hit "where the half is" "$D/G.log" G 100 100 100 100

# Dragged off, its size before, the pointer as far across it as it was.
m=$(mark "$D/G.log")
drag left 300 360 600 400
check_since "dragged away, it has its size back" "$D/G.log" "$m" "G configure 400 300 activated$"
check_hit "with the pointer as far across it" "$D/G.log" G 600 400 188 150

# A corner: a quarter. It's then put back by key, whole on the screen.
m=$(mark "$D/G.log")
drag left 500 300 1278 1
check_since "the top-right corner snaps to a quarter" "$D/G.log" "$m" "G configure 640 360 activated$"
OFF="1 1"
check_hit "where the quarter is" "$D/G.log" G 1000 100 360 100
m=$(mark "$D/G.log")
send "key super+down"
check_since "mod + down puts it back" "$D/G.log" "$m" "G configure 400 300 activated$"
check_hit "on the screen, by the corner" "$D/G.log" G 1000 100 120 100
m=$(mark "$D/G.log")
drag left 1000 100 640 1
check_since "the top edge maximizes" "$D/G.log" "$m" "G configure 1280 720 activated maximized$"
send "key super+down"
check_since "and mod + down puts that back too" "$D/G.log" "$m" "G configure 400 300 activated$"

# Two halves by key, on a window never dragged: H, 300x200 at 490,260.
send "key super+left"
"$PROBE" window H 300 200 > "$D/H.log" 2>&1 &
pids="$pids $!"
wait_for "$D/H.log" "H focus" || fail "H opened"
m=$(mark "$D/H.log")
send "key super+right"
check_since "mod + right on a window never dragged" "$D/H.log" "$m" "H configure 640 720 activated$"
OFF="100 100"
check_hit "the right half" "$D/H.log" H 700 100 60 100
OFF="700 100"
check_hit "beside the left half, filling the screen" "$D/G.log" G 100 100 100 100
m=$(mark "$D/H.log")
send "key super+up"
check_since "mod + up maximizes" "$D/H.log" "$m" "H configure 1280 720 activated maximized$"
send "key super+down"
check_since "mod + down, its size before" "$D/H.log" "$m" "H configure 300 200 activated$"

# Edge resistance: H's left edge, 6 pixels past the screen's, stops on it;
# 30 past, it goes. One on the edge leaves it freely.
OFF="1279 719"
drag left 680 300 184 300
check_hit "a window stops at the screen's edge" "$D/H.log" H 184 300 184 40
drag left 184 300 384 300
check_hit "leaves it freely" "$D/H.log" H 384 300 184 40
drag left 384 300 154 300
check_hit "and goes past once pushed further" "$D/H.log" H 50 300 80 40

# 0.4: title bars. H and G away first.
send "key super+q"
wait_for "$D/H.log" "H gone" || fail "H closed"
send "key super+q"
wait_for "$D/G.log" "G gone" || fail "G closed"
echo "-- 0.4"

# U draws its own: no title bar, so its window starts where its frame does.
"$PROBE" window U 200 100 csd > "$D/U.log" 2>&1 &
pids="$pids $!"
check "an app that draws its own decorations is told so" "$D/U.log" "U decoration client"
OFF="1279 719"
check_hit "and gets no title bar" "$D/U.log" U 550 320 10 10
send "key super+q"
wait_for "$D/U.log" "U gone" || fail "U closed"

# T asks for one: its frame is 400x332, centred at 440,194; its window
# starts 32 pixels down.
"$PROBE" window T 400 300 deco > "$D/T.log" 2>&1 &
pids="$pids $!"
check "an app that asks for a title bar is told it has one" "$D/T.log" "T decoration server"
check "and keeps its size" "$D/T.log" "T configure 400 300 activated"
check_hit "the title bar is above the window" "$D/T.log" T 450 236 10 10
m=$(mark "$D/T.log")
send "move 1279 719"; send "move 600 200"; send "click left"
none_since "the title bar's pointer and clicks aren't the window's" "$D/T.log" "$m" "T pointer\|T button"

send "wait 450" # Or the next press is that click's double.
m=$(mark "$D/T.log")
send "move 600 200"; send "press left"; send "move 500 150"; send "release left"
check_hit "dragging the title bar moves the window" "$D/T.log" T 350 186 10 10
none_since "without a click reaching it" "$D/T.log" "$m" "T button"

m=$(mark "$D/T.log")
send "move 500 150"; send "click left"; send "click left"
check_since "a double click on the title bar maximizes" "$D/T.log" "$m" "T configure 1280 688 activated maximized$"
OFF="640 10"
check_hit "the window below a title bar at the top" "$D/T.log" T 10 42 10 10
OFF="1279 719"
m=$(mark "$D/T.log")
send "move 640 10"; send "click left"; send "click left"
check_since "and another puts it back" "$D/T.log" "$m" "T configure 400 300 activated$"

# The buttons, from the right, 46 wide: close, maximize, minimize. The
# frame is at 340,144 again.
m=$(mark "$D/T.log")
send "move 670 160"; send "click left"
check_since "the maximize button" "$D/T.log" "$m" "T configure 1280 688 activated maximized$"
send "move 1210 16"; send "click left"
check_since "and on a maximized window, restore" "$D/T.log" "$m" "T configure 400 300 activated$"
m=$(mark "$D/T.log")
send "move 625 160"; send "press left"; send "move 400 400"; send "release left"
none_since "a button let go of elsewhere does nothing" "$D/T.log" "$m" "T unfocus"
send "move 625 160"; send "click left"
check_since "the minimize button hides it" "$D/T.log" "$m" "T unfocus"
m=$(mark "$D/T.log")
send "key super+shift+m"
check_since "and restore brings it back" "$D/T.log" "$m" "T focus"

# The edges around it resize: the right, then the bottom.
m=$(mark "$D/T.log")
drag_plain() { send "move $1 $2"; send "press left"; send "move $3 $4"; send "release left"; }
drag_plain 742 300 792 300
check_since "the edge beside a title bar resizes" "$D/T.log" "$m" "T configure 450 300 activated$"
drag_plain 590 478 590 518
check_since "and the one below" "$D/T.log" "$m" "T configure 450 340 activated$"

# A palette written while it runs is read again.
mkdir -p "$D/cache/wall"
printf '[colors]\nbackground = #101418\nforeground = #e0e2e8\naccent = #a0cafd\nhighlight = #bbc7db\nmuted = #8d9199\nselection_background = #2f4865\nselection_foreground = #d1e4ff\nborder_active = #a0cafd\nborder_inactive = #43474e\nurgent = #ffb4ab\n' > "$D/cache/wall/colors.tmp"
mv "$D/cache/wall/colors.tmp" "$D/cache/wall/colors.conf"
send "wait 300"

# Dragged by its title bar to the left edge, it snaps, its window below the bar.
m=$(mark "$D/T.log")
drag_plain 500 160 2 360
check_since "the title bar snaps like mod + drag" "$D/T.log" "$m" "T configure 640 688 activated$"
m=$(mark "$D/T.log")
send "move 620 16"; send "click left"
check_since "the close button" "$D/T.log" "$m" "T close"
wait_for "$D/T.log" "T gone" || fail "T closed"

# 0.5: the desktop's protocols, offered.
echo "-- 0.5"
"$PROBE" globals > "$D/globals.log" 2>&1
missing=
for global in zwlr_layer_shell_v1 ext_session_lock_manager_v1 zwlr_screencopy_manager_v1 \
    ext_image_copy_capture_manager_v1 ext_output_image_capture_source_manager_v1 zwlr_data_control_manager_v1 \
    ext_data_control_manager_v1 zwp_primary_selection_device_manager_v1 ext_idle_notifier_v1 \
    zwp_idle_inhibit_manager_v1 zwlr_gamma_control_manager_v1 zwlr_output_manager_v1 \
    zwlr_output_power_manager_v1 wp_cursor_shape_manager_v1 xdg_activation_v1 wp_viewporter \
    wp_fractional_scale_manager_v1 wp_presentation wp_single_pixel_buffer_manager_v1 \
    zwp_virtual_keyboard_manager_v1 zwlr_virtual_pointer_manager_v1 ext_workspace_manager_v1 zdwl_ipc_manager_v2 \
    ext_foreign_toplevel_image_capture_source_manager_v1; do
    grep -q "^global $global " "$D/globals.log" || missing="$missing $global"
done
[ -z "$missing" ] && pass "every protocol the desktop uses is offered" || fail "protocols missing:$missing"

# The tags as workspaces, as callia reads them: ext-workspace-v1 for the one
# shown, the window list and livia-mode-v1's places for the occupied ones.
# Tags 5 and 6, which the earlier checks leave empty.
send "key super+5"
"$PROBE" workspaces > "$D/ws.log" 2>&1 &
pids="$pids $!"
check "workspaces: 5 shown and empty" "$D/ws.log" "ws A=5 O=[0-46-9]* -"
"$PROBE" window V 200 100 > "$D/V.log" 2>&1 &
pids="$pids $!"
check "a window opened: 5 occupied, its title" "$D/ws.log" "ws A=5 O=[0-9]*5[0-9]* V"
"$PROBE" toplevels > "$D/places.log" 2>&1 &
pids="$pids $!"
check "its place: workspace 5, floating" "$D/places.log" "toplevels place V 5 floating"
send "key super+6"
check "6 shown: 5 still occupied, no title" "$D/ws.log" "ws A=6 O=[0-9]*5[0-9]* -"
send "key super+5"
send "key super+shift+6"
check "the window sent to 6" "$D/ws.log" "ws A=5 O=[0-46-9]*6[0-9]* -"
check "its place follows" "$D/places.log" "toplevels place V 6 floating"
"$PROBE" toplevels workspace V 7 > /dev/null 2>&1
check "moved to 7 by livia-mode-v1's set_workspace" "$D/places.log" "toplevels place V 7 floating"
send "key super+7"
wait_for "$D/ws.log" "ws A=7 O=[0-9]* V" || fail "7 shown with V"
send "key super+q"
check "closed: 5, 6 and 7 empty" "$D/ws.log" "ws A=7 O=[0-489]* -"
send "key super+1"

# The layer shell.
"$PROBE" layer bar top bottom 40 40 > "$D/bar.log" 2>&1 &
bar=$!
pids="$pids $bar"
check "a bar along the bottom is as wide as the output" "$D/bar.log" "bar configure 1280 40"
"$PROBE" window W 300 200 > "$D/W.log" 2>&1 &
pids="$pids $!"
wait_for "$D/W.log" "W focus" || fail "W opened"
m=$(mark "$D/W.log")
send "key super+up"
check_since "a maximized window stops at the bar" "$D/W.log" "$m" "W configure 1280 680 activated maximized$"
send "key super+left"
check_since "and so does a snapped one" "$D/W.log" "$m" "W configure 640 680 activated$"
OFF="1000 100"
check_hit "the bar has the pointer" "$D/bar.log" bar 100 700 100 20

# An overlay that takes the keyboard (callia's launcher, open).
m=$(mark "$D/W.log")
"$PROBE" layer launcher overlay centre 200 0 exclusive > "$D/launcher.log" 2>&1 &
launcher=$!
pids="$pids $launcher"
check "a layer surface with exclusive keyboard takes it" "$D/launcher.log" "launcher focus"
check_since "from the window" "$D/W.log" "$m" "W unfocus"
send "key a"
check "and gets the typing" "$D/launcher.log" "launcher key 30 pressed"
m=$(mark "$D/W.log")
send "move 100 100"; send "click left"
none_since "clicking a window doesn't take it back" "$D/W.log" "$m" "W focus"
kill "$launcher"
check_since "the window has it back when the surface goes" "$D/W.log" "$m" "W focus"

# One that takes it on demand (a panel): only when clicked.
"$PROBE" layer panel top right 300 0 on_demand > "$D/panel.log" 2>&1 &
panel=$!
pids="$pids $panel"
wait_for "$D/panel.log" "panel configure" || fail "the panel opened"
none_since "a layer surface with on-demand keyboard doesn't take it on its own" "$D/panel.log" 0 "panel focus"
m=$(mark "$D/W.log")
send "move 1200 300"; send "click left"
check "it takes it when clicked" "$D/panel.log" "panel focus"
check_since "from the window" "$D/W.log" "$m" "W unfocus"
m=$(mark "$D/W.log")
send "move 100 100"; send "click left"
check_since "and a window clicked takes it back" "$D/W.log" "$m" "W focus"
kill "$panel"

# A layer surface's popup, made as callia makes its menus (parent given by the
# layer surface after xdg_surface.get_popup): livia used to drop it and crash.
"$PROBE" layer menu top top 30 0 none popup > "$D/menu.log" 2>&1 &
menu=$!
pids="$pids $menu"
check "a layer surface's popup is configured" "$D/menu.log" "menu popup configure 60 40"
kill -0 "$livia" 2>/dev/null && pass "livia is still up after it" || fail "livia is still up after it"
kill "$menu"

m=$(mark "$D/W.log")
kill "$bar"
check_since "the bar gone, its room goes back to the windows" "$D/W.log" "$m" "W configure 640 720 activated$"
send "key super+q"
wait_for "$D/W.log" "W gone" || fail "W closed"

# A window dragged up stops under a bar along the top, where it can be held
# again, and dragged down keeps its top above the bottom.
"$PROBE" layer topbar top top 40 40 > "$D/topbar.log" 2>&1 &
topbar=$!
pids="$pids $topbar"
check "a bar along the top" "$D/topbar.log" "topbar configure 1280 40"
"$PROBE" window Y 300 200 > "$D/Y.log" 2>&1 &
pids="$pids $!"
wait_for "$D/Y.log" "Y focus" || fail "Y opened"
drag left 640 360 640 2
m=$(mark "$D/Y.log")
send "move 1 1"; send "move 640 45"
if since "$D/Y.log" "$m" "Y pointer [0-9]* 5$"; then pass "dragged up, a window stops under the top bar"
else fail "dragged up, a window stops under the top bar"; fi
drag left 640 45 640 719
m=$(mark "$D/Y.log")
send "move 1 1"; send "move 640 700"
if since "$D/Y.log" "$m" "Y pointer [0-9]* 12$"; then pass "dragged down, its top stays above the bottom"
else fail "dragged down, its top stays above the bottom"; fi
send "key super+q"
wait_for "$D/Y.log" "Y gone" || fail "Y closed"
kill "$topbar"

# The session lock, over a window: the keyboard goes to the locker, no key
# binding works, and nothing changes until it unlocks.
"$PROBE" window X 300 200 > "$D/X.log" 2>&1 &
pids="$pids $!"
wait_for "$D/X.log" "X focus" || fail "X opened"
m=$(mark "$D/X.log")
"$PROBE" lock > "$D/lock.log" 2>&1 &
locker=$!
pids="$pids $locker"
check "the session locks" "$D/lock.log" "lock locked"
check "its surface covers the output" "$D/lock.log" "lock configure 1280 720"
check "and has the keyboard" "$D/lock.log" "lock focus"
check_since "the window loses it" "$D/X.log" "$m" "X unfocus"
send "key super+q"
check "locked, keys go to the locker" "$D/lock.log" "lock key 16 pressed"
none_since "and no binding runs (super+q didn't close the window)" "$D/X.log" "$m" "X close"
send "move 640 360"; send "click left"
none_since "the window under the lock gets no pointer" "$D/X.log" "$m" "X pointer\\|X button"

# The locker killed: still locked, and another can take over and unlock.
kill -KILL "$locker"
send "wait 300"
send "key a"
none_since "a crashed locker leaves it locked" "$D/X.log" "$m" "X key\\|X focus"
"$PROBE" lock > "$D/lock2.log" 2>&1 &
pids="$pids $!"
check "another locker takes over" "$D/lock2.log" "lock focus"
send "key escape"
check "and unlocks" "$D/lock2.log" "lock unlocked"
check_since "the window has the keyboard back" "$D/X.log" "$m" "X focus"
send "key super+q"
wait_for "$D/X.log" "X gone" || fail "X closed"

# 0.6: X11 apps, through XWayland started on the first one.
echo "-- 0.6"
if ! command -v Xwayland > /dev/null || [ -z "$XPROBE" ]; then
    echo "skip X11: no Xwayland or xprobe"
else
export DISPLAY=$(sed -n 's/.*X11 apps on //p' "$D/livia2.log")
xwayland() { pgrep -f "^Xwayland $DISPLAY " > /dev/null; }
xwayland && fail "no XWayland before an X11 app" || pass "no XWayland before an X11 app"
send "move 1000 600"
"$XPROBE" XA 400 300 menu > "$D/XA.log" 2>&1 &
pids="$pids $!"
check "an X11 window opens and is focused" "$D/XA.log" "XA focus"
xwayland && pass "XWayland started for it" || fail "XWayland started for it"
# Centred, under a 32 px title bar: the frame 440,194 to 840,526.
check "centred, under a title bar" "$D/XA.log" "XA configure 440 226 400 300"
m=$(mark "$D/XA.log")
send "key a"
check_since "it has the keyboard" "$D/XA.log" "$m" "XA key 38"

"$XPROBE" XB 400 300 nodeco > "$D/XB.log" 2>&1 &
pids="$pids $!"
check "one asking for no decorations gets no title bar" "$D/XB.log" "XB configure 440 210 400 300"
check "and the focus" "$D/XB.log" "XB focus"
check "the other loses it" "$D/XA.log" "XA unfocus"
# XA's title bar shows above XB: a click there focuses it.
m=$(mark "$D/XA.log")
send "move 500 200"; send "click left"
check_since "clicking an X11 window's title bar focuses it" "$D/XA.log" "$m" "XA focus"
none_since "the title bar's click isn't the window's" "$D/XA.log" "$m" "XA button"
# Dragged by its bar 100 right and 100 down, X hears where it went. (After
# a pause: two presses quickly are a double click, which maximizes.)
send "wait 450"
m=$(mark "$D/XA.log")
send "move 500 200"; send "press left"; send "move 550 250"; send "move 600 300"; send "release left"
check_since "dragging the bar moves it, and X is told" "$D/XA.log" "$m" "XA configure 540 326 400 300"
# A click inside opens its menu (override redirect) at the pointer.
m=$(mark "$D/XA.log")
send "move 600 400"; send "click left"
check_since "a click inside is the window's, in its own coordinates" "$D/XA.log" "$m" "XA button 1 60 74"
check_since "its menu opens" "$D/XA.log" "$m" "XA-menu mapped"
check_since "where X put it" "$D/XA.log" "$m" "XA-menu configure 600 400 120 80"
send "move 650 450"
check_since "the menu, over the window, gets the pointer" "$D/XA.log" "$m" "XA-menu pointer"
send "click left"
check_since "and its click" "$D/XA.log" "$m" "XA-menu button 1"
m=$(mark "$D/XA.log")
send "key super+shift+f"
check_since "maximized: all of the output under the bar" "$D/XA.log" "$m" "XA configure 0 32 $W $((H - 32))"
send "key super+f"
check_since "fullscreen: all of it, no bar" "$D/XA.log" "$m" "XA configure 0 0 $W $H"
send "key super+f"
send "key super+shift+f"
check_since "and back" "$D/XA.log" "$m" "XA configure 540 326 400 300"
send "move 1000 100"
send "key super+left"
check_since "snapped to the left half" "$D/XA.log" "$m" "XA configure 0 32 $((W / 2)) $((H - 32))"
send "key super+down"
send "key super+q"
check "super+q asks it to close" "$D/XA.log" "XA close"
check "XB has the focus back" "$D/XB.log" "XB focus"
send "move 640 360"; send "click right"
send "key super+q"
check "XB closes too" "$D/XB.log" "XB close"

# A game: mapped fullscreen, going windowed and back as its settings do.
mkfifo "$D/XF.in"
"$XPROBE" XF 800 600 nodeco fullscreen < "$D/XF.in" > "$D/XF.log" 2>&1 &
pids="$pids $!"
exec 4> "$D/XF.in"
check "a game mapped fullscreen gets all of the output" "$D/XF.log" "XF configure 0 0 $W $H"
check "and the focus" "$D/XF.log" "XF focus"
# Another window focused (Alt+Tab, or one opening) shows over it.
"$XPROBE" XG 300 200 nodeco > "$D/XG.log" 2>&1 &
pids="$pids $!"
check "a window opening over a fullscreen game is focused" "$D/XG.log" "XG focus"
m=$(mark "$D/XG.log")
send "move $cx $cy"; send "click left"
check_since "and shown over it: the click is its" "$D/XG.log" "$m" "XG button"
send "key super+q"
check "it closes" "$D/XG.log" "XG close"
check "the game has the focus back" "$D/XF.log" "XF focus"
m=$(mark "$D/XF.log")
send "move 1 1"; send "move $cx $cy"; send "click left"
check_since "and is over everything again" "$D/XF.log" "$m" "XF button"
# Its size asked for while fullscreen, then leaving it: that size.
m=$(mark "$D/XF.log")
echo "windowed 640 480" >&4
check_since "windowed: the size it asked for while fullscreen" "$D/XF.log" "$m" "XF configure [0-9]* [0-9]* 640 480"
m=$(mark "$D/XF.log")
echo "fullscreen" >&4
check_since "fullscreen again" "$D/XF.log" "$m" "XF configure 0 0 $W $H"
# Unmapped, sized and mapped again windowed: its own size, not its last place.
m=$(mark "$D/XF.log")
echo "remap 500 400" >&4
check_since "mapped again windowed" "$D/XF.log" "$m" "XF mapped"
sleep 0.5
grep "XF configure" "$D/XF.log" | tail -n 1 | grep -q " 500 400$" &&
    pass "at the size it gave itself, not its last place's" ||
    fail "at the size it gave itself, not its last place's ($D/XF.log: $(grep "XF configure" "$D/XF.log" | tail -n 1))"
exec 4>&-
send "move $cx $cy"; send "click left"
send "key super+q"
check "the game closes" "$D/XF.log" "XF close"

# A game fullscreen the old way (ETS2): no decorations, sized and placed over
# the whole output, never asking for fullscreen. Over the bar like one that
# asks; windowed again by asking for a window's size.
mkfifo "$D/XL.in"
"$XPROBE" XL 640 480 nodeco < "$D/XL.in" > "$D/XL.log" 2>&1 &
pids="$pids $!"
exec 4> "$D/XL.in"
check "a game without decorations opens" "$D/XL.log" "XL focus"
m=$(mark "$D/XL.log")
echo "place 0 0 $W $H" >&4
check_since "it covers the output" "$D/XL.log" "$m" "XL configure 0 0 $W $H"
sleep 0.3
m=$(mark "$D/XL.log")
send "move $cx 10"; send "click left"
check_since "over the bar: a click on the bar's place is its" "$D/XL.log" "$m" "XL button 1 $cx 10"
m=$(mark "$D/XL.log")
echo "place 100 100 640 480" >&4
check_since "windowed again where it asked" "$D/XL.log" "$m" "XL configure 100 100 640 480"
# Minimizing itself (Wine, a game losing focus): X is told, and told again
# when it's brought back.
m=$(mark "$D/XL.log")
echo "iconify" >&4
check_since "minimizing itself, X says it's iconic" "$D/XL.log" "$m" "XL state iconic"
"$PROBE" toplevels activate XL > /dev/null
check_since "brought back, X says it's normal" "$D/XL.log" "$m" "XL state normal"
check_since "and it has the focus" "$D/XL.log" "$m" "XL focus"
# Resized by the user: the size where the drag ends, whatever was held back
# while it drew.
m=$(mark "$D/XL.log")
send "down super"; send "move 700 540"; send "press right"
for step in 1 2 3 4 5 6 7 8 9 10; do send "move $((700 + step * 10)) $((540 + step * 5))"; done
send "release right"; send "up super"
check_since "resized: the size where the drag ended" "$D/XL.log" "$m" "XL configure 100 100 740 530"
exec 4>&-
send "key super+q"
check "it closes" "$D/XL.log" "XL close"
fi

# Games: the pointer locked, its motion as it is.
"$PROBE" globals > "$D/globals6.log" 2>&1
missing=
for global in zwp_relative_pointer_manager_v1 zwp_pointer_constraints_v1 wp_tearing_control_manager_v1; do
    grep -q "^global $global " "$D/globals6.log" || missing="$missing $global"
done
[ -z "$missing" ] && pass "pointer constraints, relative pointer and tearing control offered" ||
    fail "protocols missing:$missing"
send "move 10 10"
"$PROBE" window L 300 200 lock > "$D/L.log" 2>&1 &
pids="$pids $!"
check "a game's window opens" "$D/L.log" "L focus"
send "move 640 360"
check "its pointer lock takes hold with the pointer over it" "$D/L.log" "L locked"
m=$(mark "$D/L.log")
send "rel 15 -7"
check_since "the mouse's motion comes as it is" "$D/L.log" "$m" "L relative 15 -7"
send "rel 2000 0"
send "rel 0 2000"
none_since "locked, the pointer stays" "$D/L.log" "$m" "L leave"
send "move 10 10"
check_since "taken away (an absolute move), it's let go" "$D/L.log" "$m" "L unlocked"
m=$(mark "$D/L.log")
send "move 640 360"
check_since "and back, it takes hold again" "$D/L.log" "$m" "L locked"
send "key super+q"
wait_for "$D/L.log" "L gone" || fail "L closed"

# 0.7: tiling, on tag 7, which nothing else has used. 1280x720, gaps 8
# round and between, borders 2: a lone window's tile is 8,8 1264x704, its
# inside 1260x700 from 10,10. Hyprland's dwindle: a new window halves the
# focused one's tile along its longer side, 628 and 628 with a gap of 8.
echo "-- 0.7"
send "key super+7"
send "move 1 1"
"$PROBE" mode > "$D/mode.log" 2>&1 &
pids="$pids $!"
check "the mode protocol: floating to start" "$D/mode.log" "mode floating"
send "key super+space"
check "super+space: tiling" "$D/mode.log" "mode tiling"
"$PROBE" window T1 400 300 > "$D/T1.log" 2>&1 &
pids="$pids $!"
check "a lone window fills the screen within the gaps" "$D/T1.log" "T1 configure 1260 700"
OFF="1 1"
check_hit "inside its border" "$D/T1.log" T1 20 20 10 10
"$PROBE" window T2 420 310 > "$D/T2.log" 2>&1 &
pids="$pids $!"
check "a second window splits the first's tile, side by side" "$D/T2.log" "T2 configure 624 700"
check "the first keeps the left half" "$D/T1.log" "T1 configure 624 700"
"$PROBE" window T3 440 320 > "$D/T3.log" 2>&1 &
pids="$pids $!"
check "a third splits the focused second, one above the other" "$D/T3.log" "T3 configure 624 344"
check "the second keeps the top" "$D/T2.log" "T2 configure 624 344"
check_hit "the third under it" "$D/T3.log" T3 700 380 54 14
m=$(mark "$D/T1.log"); m2=$(mark "$D/T2.log"); m3=$(mark "$D/T3.log")
check_hit "the first, back on the left" "$D/T1.log" T1 100 380 90 370
check_since "focus follows the pointer" "$D/T1.log" "$m" "T1 focus"
"$PROBE" window T4 300 300 > "$D/T4.log" 2>&1 &
pids="$pids $!"
check "a fourth splits the focused first, not the last" "$D/T4.log" "T4 configure 624 344"
check_since "the first keeps its top half" "$D/T1.log" "$m" "T1 configure 624 344"
check_hit "the others stay where they were: the second's far corner" "$D/T2.log" T2 1269 353 623 343
check_hit "and the third's" "$D/T3.log" T3 1269 709 623 343
check_hit "the fourth, under the first" "$D/T4.log" T4 100 600 90 234
m=$(mark "$D/T1.log")
send "key super+q"
wait_for "$D/T4.log" "T4 gone" || fail "T4 closed"
check_since "closed, its space goes back to the one it split" "$D/T1.log" "$m" "T1 configure 624 700"
m=$(mark "$D/T1.log"); m3=$(mark "$D/T3.log")
check_hit "the third, bottom right" "$D/T3.log" T3 900 500 254 134
send "key super+shift+h"
check_since "swap left: the third takes the left half" "$D/T3.log" "$m3" "T3 configure 624 700"
check_since "the first its place" "$D/T1.log" "$m" "T1 configure 624 344"
m=$(mark "$D/T3.log"); m2=$(mark "$D/T2.log")
send "key super+shift+space"
check_since "toggle-floating: back to its own size" "$D/T3.log" "$m" "T3 configure 440 320"
check_since "its space to the one that split it" "$D/T2.log" "$m2" "T2 configure 624 700"
"$PROBE" window FR 300 200 > "$D/FR.log" 2>&1 &
pids="$pids $!"
check "a rule's window opens" "$D/FR.log" "FR focus"
OFF="1 700"
check_hit "floating, centred over the tiles" "$D/FR.log" FR 500 270 10 10
send "key super+q"
wait_for "$D/FR.log" "FR gone" || fail "FR closed"
# T1, on the right (644,8 628x704), dragged onto T2 on the left: they
# trade places, both still tiled.
m1=$(mark "$D/T1.log"); m2=$(mark "$D/T2.log")
drag left 1000 400 300 400
check_hit "a tile dropped on another: the other takes its place" "$D/T2.log" T2 1000 400 354 390
check_hit "and it the other's" "$D/T1.log" T1 300 400 290 390
none_since "neither floats" "$D/T1.log" "$m1" "T1 configure 628 704"
send "key super+shift+space"
check_since "toggle-floating: its own size" "$D/T1.log" "$m1" "T1 configure 400 300"
check_since "the last tile has the screen" "$D/T2.log" "$m2" "T2 configure 1260 700"
send "key super+shift+g"
check_since "toggle-gaps: none" "$D/T2.log" "$m2" "T2 configure 1276 716"
send "key super+shift+space"
check_since "tiled again: back in its half" "$D/T1.log" "$m1" "T1 configure 636 716"
check_since "the other in the other half" "$D/T2.log" "$m2" "T2 configure 636 716"
# mod + right drag on T1 (0,0 640x720), from near its left edge: the line
# at its right edge, the only one, follows the pointer to 960.
m1=$(mark "$D/T1.log"); m2=$(mark "$D/T2.log")
drag right 100 360 960 360
check_since "mod + right drag on a tile moves its split" "$D/T1.log" "$m1" "T1 configure 956 716"
check_since "the other tile gives up the room" "$D/T2.log" "$m2" "T2 configure 316 716"
none_since "and stays tiled, not at its floating size" "$D/T2.log" "$m2" "T2 configure 420 310"
send "key super+o"
check_since "toggle-split: one above the other, the ratio kept" "$D/T1.log" "$m1" "T1 configure 1276 536"
check_since "the other below" "$D/T2.log" "$m2" "T2 configure 1276 176"
m2=$(mark "$D/T2.log")
"$PROBE" mode floating > "$D/mode2.log" 2>&1 &
pids="$pids $!"
check "floating through the protocol" "$D/mode.log" "mode floating"
check_since "every window back to its floating size" "$D/T2.log" "$m2" "T2 configure 420 310"
check "it's floating again" "$D/mode2.log" "mode floating"
for w in T1 T2 T3; do
    send "move 1 1"
    send "key super+7"
done
pkill -f "probe window T[1234]" 2>/dev/null
send "key super+1"

# 0.8: the window list, attention and super alone, on tag 8, floating.
# U1 and U2 300x200, centred: 490,260 to 790,460; U3 500x400 under them,
# 390,160 to 890,560.
echo "-- 0.8"
send "key super+8"
send "move 1 1"
"$PROBE" toplevels > "$D/TL.log" 2>&1 &
pids="$pids $!"
"$PROBE" window U1 300 200 > "$D/U1.log" 2>&1 &
pids="$pids $!"
check "a window opened is in the list" "$D/TL.log" "toplevel U1"
check "focused, it's activated" "$D/TL.log" "state U1 activated$"
"$PROBE" window U2 300 200 activate > "$D/U2.log" 2>&1 &
u2=$!
pids="$pids $u2"
wait_for "$D/U2.log" "U2 focus" || fail "U2 opened"
check "another focused: the first isn't" "$D/TL.log" "state U1$"
m=$(mark "$D/U1.log")
"$PROBE" toplevels activate U1 > /dev/null
check_since "activate from the list focuses it" "$D/U1.log" "$m" "U1 focus"
m=$(mark "$D/TL.log"); m2=$(mark "$D/U2.log")
kill -USR1 "$u2"
check_since "a window asking for focus with no input behind it" "$D/U2.log" "$m2" "activation asked"
check_since "is urgent" "$D/TL.log" "$m" "urgent U2 1"
none_since "and doesn't get the focus" "$D/U2.log" "$m2" "U2 focus"
m=$(mark "$D/TL.log")
"$PROBE" toplevels activate U2 > /dev/null
check_since "activated from the list, it gets it" "$D/U2.log" "$m2" "U2 focus"
check_since "and isn't urgent any more" "$D/TL.log" "$m" "urgent U2 0"
"$PROBE" window U3 500 400 activate=serial > "$D/U3.log" 2>&1 &
u3=$!
pids="$pids $u3"
wait_for "$D/U3.log" "U3 focus" || fail "U3 opened"
"$PROBE" toplevels activate U1 > /dev/null
wait_for "$D/U3.log" "U3 unfocus" || fail "U3 unfocused"
m3=$(mark "$D/U3.log"); m=$(mark "$D/TL.log")
send "move 400 170"
wait_for "$D/U3.log" "U3 pointer" || fail "the pointer over U3"
kill -USR1 "$u3"
check_since "asking with a token from its own input: focused" "$D/U3.log" "$m3" "U3 focus"
none_since "not urgent" "$D/TL.log" "$m" "urgent U3 1"
m=$(mark "$D/TL.log")
"$PROBE" toplevels minimize U3 > /dev/null
check_since "minimize from the list" "$D/TL.log" "$m" "state U3 minimized"
"$PROBE" toplevels restore U3 > /dev/null
check_since "restore from the list" "$D/TL.log" "$m" "state U3\( activated\)\?$"
"$PROBE" toplevels close U2 > /dev/null
check "close from the list" "$D/U2.log" "U2 close"
check "and it leaves the list" "$D/TL.log" "closed U2"
rm -f "$D/tapped"
send "down super"
send "up super"
if wait_for "$D/tapped" "" 30 || [ -e "$D/tapped" ]; then pass "super alone runs its binding"; else fail "super alone runs its binding"; fi
rm -f "$D/tapped"
send "key super+8"
send "down super"
send "click left"
send "up super"
sleep 0.3
if [ -e "$D/tapped" ]; then fail "super with a key or a click runs nothing"; else pass "super with a key or a click runs nothing"; fi
pkill -f "probe window U[123]" 2>/dev/null
send "key super+1"

# 0.9: the rest of livia.conf, on tag 7, floating: rules, [input],
# [appearance], [monitor], and mistakes keeping what was there.
echo "-- 0.9"
send "key super+7"
send "move 1 1"
cp "$CONF" "$D/base.conf"
# conf [SED]: the base config, edited by SED, with stdin after it.
conf() {
    { sed "${1:-}" "$D/base.conf"; cat; } > "$CONF.new"
    mv "$CONF.new" "$CONF"
}
m=$(mark "$D/livia2.log")
conf <<EOF

[rule]
title = Ruled*
size = 300x200
position = 100,50

[rule]
app_id = Tagged
tag = 6

[rule]
app_id = Bare
title_bar = false

[appearance]
title_bar_height = 40

[input]
repeat_rate = 30
layout = de
EOF
sleep 0.5
none_since "the new sections read without a complaint" "$D/livia2.log" "$m" "livia.conf:"
"$PROBE" window Deco 300 200 deco > "$D/Deco.log" 2>&1 &
pids="$pids $!"
check "title_bar_height: a title bar 40 high" "$D/Deco.log" "Deco decoration server"
wait_for "$D/Deco.log" "Deco focus" || fail "Deco opened"
# Centred, 300 by 200 under a 40 bar: 490,240; its surface at 490,280.
check_hit "and the window under it" "$D/Deco.log" Deco 500 290 10 10
check "[input] layout: the keyboard's keymap" "$D/Deco.log" "Deco keymap German"
check "[input] repeat_rate" "$D/Deco.log" "Deco repeat 30 600"
"$PROBE" window Bare 300 200 deco > "$D/Bare.log" 2>&1 &
pids="$pids $!"
check "a rule's title_bar = false: no title bar, though asked for" "$D/Bare.log" "Bare decoration client"
"$PROBE" window Tagged 300 200 > "$D/Tagged.log" 2>&1 &
pids="$pids $!"
wait_for "$D/Tagged.log" "Tagged configure" || fail "Tagged opened"
none_since "a rule's tag: it opens on that tag, not this one" "$D/Tagged.log" 0 "Tagged focus"
"$PROBE" window RuledA 600 500 > "$D/RA.log" 2>&1 &
pids="$pids $!"
check "a rule by title: its size from the first configure" "$D/RA.log" "RuledA configure 300 200"
wait_for "$D/RA.log" "RuledA focus" || fail "RuledA opened"
check_hit "and its position" "$D/RA.log" RuledA 110 60 10 10
send "key super+6"
check "on the tag the rule gave" "$D/Tagged.log" "Tagged focus"
send "key super+7"
wait_for "$D/RA.log" "RuledA focus" || fail "back on tag 7"

# Mistakes: a key misspelt keeps its binding; a bad value keeps the last
# good one, not the default; a layout xkb doesn't know keeps the keymap.
m=$(mark "$D/livia2.log"); ma=$(mark "$D/RA.log")
conf 's/^super+q = close$/super+qq = close/' <<EOF

[input]
repeat_rate = fast
repeat_delay = 500
layout = nosuchlayout
EOF
check_since "a bad value is reported with its line" "$D/livia2.log" "$m" "livia.conf:[0-9]*: 'fast' isn't a rate"
check_since "and keeps the last good one, 30, not the default" "$D/RA.log" "$ma" "RuledA repeat 30 500"
check_since "a layout xkb doesn't know is reported" "$D/livia2.log" "$m" "xkb has no keymap for layout nosuchlayout"
check_since "and the keymap stays German" "$D/RA.log" "$ma" "RuledA keymap German"
check_since "a misspelt key is reported" "$D/livia2.log" "$m" "no key is called 'qq'"
check_since "and its binding kept" "$D/livia2.log" "$m" "kept what it was before"
send "key super+q"
check "the kept binding works" "$D/RA.log" "RuledA close"
m=$(mark "$D/livia2.log"); mb=$(mark "$D/Bare.log")
conf 's/^super+q = close$/super+q = clsoe/' <<EOF

[input]
layout = us
EOF
check_since "a misspelt action keeps the binding for those keys" "$D/livia2.log" "$m" "kept what it was before"
check_since "a layout saved applies to the windows open" "$D/Bare.log" "$mb" "Bare keymap English (US)"
wait_for "$D/Bare.log" "Bare focus" || fail "Bare focused"
send "key super+q"
check "and that binding works" "$D/Bare.log" "Bare close"

# [monitor], last: the output's mode and scale, as a window sees them.
m=$(mark "$D/Deco.log")
conf <<EOF

[monitor]
name = HEADLESS-1
mode = 1024x768
scale = 2
EOF
check_since "[monitor] mode" "$D/Deco.log" "$m" "Deco output 1024 768"
check_since "[monitor] scale" "$D/Deco.log" "$m" "Deco scale 2"
m=$(mark "$D/Deco.log")
conf < /dev/null
check_since "the section gone, the scale goes back" "$D/Deco.log" "$m" "Deco scale 1"
pkill -f "probe window (Deco|Bare|Tagged|RuledA)" 2>/dev/null

send "key super+shift+q"
n=0
while kill -0 "$livia" 2>/dev/null && [ "$n" -lt 100 ]; do sleep 0.1; n=$((n + 1)); done
if kill -0 "$livia" 2>/dev/null; then fail "super+shift+q quits"; kill -KILL "$livia"; fi
wait "$livia"
status=$?
pids=
[ "$status" -eq 0 ] && pass "quit: exit 0" || fail "quit: exit $status"
echo "-- --greeter"
# The login screen's compositor: no config read or written, no XWayland,
# no title bars, and it exits as its command does.
DISPLAY=:9 XDG_CONFIG_HOME="$D/greeter-config" "$LIVIA" --greeter \
    "echo \"display \${DISPLAY:-none}\" > '$D/greeter.env'; '$PROBE' globals > '$D/greeter.globals'; exit 3" \
    > "$D/greeter.log" 2>&1 &
greeter=$!
n=0
while kill -0 "$greeter" 2>/dev/null && [ "$n" -lt 100 ]; do sleep 0.1; n=$((n + 1)); done
if kill -0 "$greeter" 2>/dev/null; then fail "--greeter ends with its command"; kill -KILL "$greeter"; fi
wait "$greeter"
status=$?
[ "$status" -eq 3 ] && pass "--greeter exits as its command did" || fail "--greeter: exit $status, not 3"
[ ! -e "$D/greeter-config/livia" ] && pass "--greeter writes no config" || fail "--greeter wrote a config"
check "--greeter: no X display" "$D/greeter.env" "display none"
check "--greeter: the command could connect" "$D/greeter.globals" "global wl_compositor"
check_not "--greeter: no title bars offered" "$D/greeter.globals" "zxdg_decoration_manager_v1"
XDG_CONFIG_HOME="$D/greeter-config" "$LIVIA" --greeter "kill -KILL \$\$" > "$D/greeter2.log" 2>&1
status=$?
[ "$status" -eq 137 ] && pass "--greeter: a killed command is 128 + its signal" || fail "--greeter: exit $status, not 137"

if grep -q -E 'ERROR: (Address|Leak)Sanitizer|runtime error' "$D/livia.log" "$D/livia2.log" "$D/first.log" \
    "$D/greeter.log" "$D/greeter2.log"; then
    fail "clean under the sanitizers (see $D/livia*.log)"
else
    pass "clean under the sanitizers"
fi

echo
[ "$failures" -eq 0 ] && echo "all passed" || echo "$failures failed"
[ "$failures" -eq 0 ]
