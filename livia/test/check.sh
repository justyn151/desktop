#!/bin/sh
# livia's checks, headless: check.sh LIVIA PROBE
# Runs livia on wlroots' headless backend with pixman, drives it through
# probe's virtual keyboard and pointer, and reads what probe's windows saw.
# Nothing touches the running session: its own runtime and config dirs.
set -u
LIVIA=$(realpath "$1")
PROBE=$(realpath "$2")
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
export XDG_RUNTIME_DIR="$D/run" XDG_CONFIG_HOME="$D/config"
export WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:abort_on_error=0}"
mkdir -m 700 "$D/run"

# First start: the defaults are written, and SIGTERM ends livia cleanly.
"$LIVIA" > "$D/first.log" 2>&1 &
first=$!
wait_for "$D/first.log" "running on" || fail "first start"
if cmp -s "$D/config/livia/livia.conf" "$(dirname "$0")/../livia.conf"; then
    pass "the defaults written on first start"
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
if grep -q -E 'ERROR: (Address|Leak)Sanitizer|runtime error' "$D/livia.log" "$D/first.log"; then
    fail "clean under the sanitizers (see $D/livia.log)"
else
    pass "clean under the sanitizers"
fi

echo
[ "$failures" -eq 0 ] && echo "all passed" || echo "$failures failed"
[ "$failures" -eq 0 ]
