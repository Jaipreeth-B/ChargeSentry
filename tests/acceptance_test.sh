#!/bin/sh
# ChargeSentry acceptance tests, run with simulators instead of hardware:
#   cs_uno_sim (real Uno firmware logic over FIFOs), cs_fake_esp32 (ESP32 frames),
#   cs_bay2_sim, cs_bay1_net, cs_supervisor, cs_isolator.
# Mirrors the build guide's acceptance table with shortened timeouts.
#
#   ./tests/acceptance_test.sh [build/host]
# Works on Linux and on a QNX target (uses only POSIX sh, kill, sleep, grep).
set -u
# Binary dir: the argument, else the script's own dir when the binaries sit
# next to it (copied to a QNX target), else the host build.
HERE=$(cd "$(dirname "$0")" && pwd)
if [ -n "${1:-}" ]; then B=$1
elif [ -x "$HERE/cs_isolator" ]; then B=$HERE
else B=build/host; fi
if [ ! -x "$B/cs_isolator" ]; then
    echo "no ChargeSentry binaries in '$B' - pass the folder holding cs_isolator, e.g. ./acceptance_test.sh ." >&2
    exit 2
fi
W=/tmp/cs_accept.$$
rm -rf "$W" && mkdir -p "$W" || exit 1
NAME=cs_accept_$$
PORT=$((15000 + $$ % 1000))
STATE=$W/uno_state
PASS=0
FAIL=0
PIDS=""

cleanup() {
    for p in $PIDS; do kill -CONT "$p" 2>/dev/null; kill "$p" 2>/dev/null; done
    sleep 0.3
    for p in $PIDS; do kill -9 "$p" 2>/dev/null; done
    if [ "$FAIL" -eq 0 ] && [ -z "${KEEP:-}" ]; then rm -rf "$W"; else echo "logs kept in $W"; fi
}
trap cleanup EXIT INT TERM

ok()   { PASS=$((PASS + 1)); echo "  PASS: $1"; }
bad()  { FAIL=$((FAIL + 1)); echo "  FAIL: $1"; }
ctl()  { "$B/cs_ctl" --name "$NAME" "$@"; }
state(){ cat "$STATE" 2>/dev/null; }

# wait_state "<r1> <r2>" timeout_tenths description
wait_state() {
    i=0
    while [ $i -lt "$2" ]; do
        case "$(state)" in "$1"*) ok "$3 (LEDs '$1' after ~$((i * 100)) ms)"; return 0 ;; esac
        sleep 0.1; i=$((i + 1))
    done
    bad "$3 (expected '$1', Uno state is '$(state)')"
    return 1
}
# hold_state "<r1> <r2>" tenths description : must stay that way
hold_state() {
    i=0
    while [ $i -lt "$2" ]; do
        case "$(state)" in "$1"*) ;; *) bad "$3 (changed to '$(state)')"; return 1 ;; esac
        sleep 0.1; i=$((i + 1))
    done
    ok "$3"
}
expect_log() {
    if grep -q "$1" "$W/events.csv"; then ok "$2"; else bad "$2 (no '$1' in event log)"; fi
}
rearm() {
    i=0
    while [ $i -lt 30 ]; do
        ctl rearm "$1" >/dev/null 2>&1 && return 0
        sleep 0.1; i=$((i + 1))
    done
    ctl rearm "$1"
    return 1
}
start_isolator() {
    "$B/cs_isolator" --name "$NAME" --serial "fifo:$W/uno" --stale-ms 1500 --tick-ms 50 --hb-ms 100 \
        --uno-ack-timeout-ms 600 --log "$W/events.csv" --prio 0 --log-prio 0 >>"$W/isolator.log" 2>&1 &
    ISO=$!
    PIDS="$PIDS $ISO"
}

echo "ChargeSentry acceptance tests (work dir $W)"
"$B/cs_uno_sim" --link "fifo:$W/uno" --timeout-ms 800 --state-file "$STATE" >"$W/uno.log" 2>&1 &
PIDS="$PIDS $!"
start_isolator
sleep 0.5
"$B/cs_supervisor" --name "$NAME" --max-restarts 2 --window-ms 20000 --backoff-ms 300 \
    --bay1 "$B/cs_bay1_net --name $NAME --port $PORT --quiet" \
    --bay2 "$B/cs_bay2_sim --name $NAME --period-ms 300 --high-count 4 --quiet" >"$W/supervisor.log" 2>&1 &
SUP=$!
PIDS="$PIDS $SUP"
"$B/cs_fake_esp32" --port "$PORT" --period-ms 300 --quiet >"$W/esp32.log" 2>&1 &
ESP=$!
PIDS="$PIDS $ESP"
sleep 1.2

echo "[0] start-up"
hold_state "0 0" 5 "both LEDs off at start-up (bays DISARMED)"
rearm all && wait_state "1 1" 10 "operator re-arm lights both bays"

echo "[1] stop Bay 1 samples"
kill -STOP "$ESP"
wait_state "0 1" 30 "Bay 1 dark after stale timeout, Bay 2 stays lit"
expect_log "TRIP,STALE_DATA" "log records STALE_DATA trip"
kill -CONT "$ESP"
hold_state "0 1" 10 "Bay 1 stays OFF when samples resume (latched)"
rearm 1 && wait_state "1 1" 10 "Bay 1 back after healthy samples + re-arm"

echo "[2] inject a high Bay 2 value"
BAY2=$(grep 'bay 2 monitor started pid' "$W/supervisor.log" | tail -1 | sed 's/.*pid \([0-9]*\).*/\1/')
kill -USR1 "$BAY2"
wait_state "1 0" 15 "only Bay 2 trips on over-temperature"
expect_log ",2,TRIP,OVER_TEMP,SIMULATED," "log labels the Bay 2 input as SIMULATED"
if ctl rearm 2 >/dev/null 2>&1; then bad "re-arm refused while still hot"; else ok "re-arm refused while still hot"; fi
sleep 1.5
rearm 2 && wait_state "1 1" 10 "Bay 2 back after cool samples + re-arm"

echo "[3] freeze the QNX controller with both LEDs lit"
kill -STOP "$ISO"
wait_state "0 0" 15 "Uno watchdog releases both relays"
grep -q "WATCHDOG" "$W/uno.log" && ok "Uno logged heartbeat timeout" || bad "Uno logged heartbeat timeout"
kill -CONT "$ISO"
hold_state "0 0" 10 "resumed controller cannot re-energise (latched)"
rearm all && wait_state "1 1" 15 "explicit re-arm after healthy inputs restores both"

echo "[4] kill and restart the controller"
kill -9 "$ISO"
wait_state "0 0" 15 "controller crash -> Uno cutoff"
start_isolator
sleep 1
hold_state "0 0" 10 "restarted controller keeps outputs OFF (DISARMED)"
rearm all && wait_state "1 1" 15 "manual re-arm after restart"

echo "[5] Bay 2 monitor crash loop"
for n in 1 2 3; do
    P=$(grep 'bay 2 monitor .*pid' "$W/supervisor.log" | tail -1 | sed 's/.*pid \([0-9]*\).*/\1/')
    kill -9 "$P" 2>/dev/null
    sleep 0.6
done
sleep 0.5
grep -q "NOT restarting" "$W/supervisor.log" && ok "supervisor gives up after repeated crashes" \
    || bad "supervisor gives up after repeated crashes"
wait_state "1 0" 30 "Bay 2 disabled, Bay 1 unaffected"
if ctl rearm 2 >/dev/null 2>&1; then bad "re-arm of failed monitor refused"; else ok "re-arm of failed monitor refused"; fi
expect_log "MONITOR_FAILED" "log records MONITOR_FAILED"

echo
"$B/cs_report" "$W/events.csv"
echo
echo "acceptance: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
