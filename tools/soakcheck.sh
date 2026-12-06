#!/bin/sh
# soakcheck: a miniature of the graded 48-hour soak (make soakcheck). Runs the
# whole system under dskyd in its own folders (never the real soak's), injects
# faults on a schedule, then reads the log and says PASS or FAIL, with reasons.
#
#   tools/soakcheck.sh [--minutes N]        on the Pi, live sensors (default 60)
#   tools/soakcheck.sh --fake --fast        the script itself on any machine:
#                                           fake children, 1 "minute" = 2 s.
#                                           Proves the script, not the device.
#
# Schedule, in minutes: 5 kill -9 cloudd, 10 kill -9 stored, 15 kill -9
# fusiond, 20-23 cloudd paused (SIGSTOP: a hang the IR's freshness shows),
# then quiet until the end, then SIGTERM. Heartbeats every 5 minutes.
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
minutes=60
fake=0
unit=60                 # seconds per minute of the schedule
while [ $# -gt 0 ]; do
    case "$1" in
    --minutes) minutes=$2; shift 2 ;;
    --fake) fake=1; shift ;;
    --fast) unit=2; shift ;;
    *) echo "usage: soakcheck.sh [--minutes N] [--fake] [--fast]" >&2; exit 1 ;;
    esac
done
[ "$minutes" -ge 30 ] || { echo "soakcheck: --minutes must be at least 30 (the schedule needs it)" >&2; exit 1; }

if [ "$fake" -eq 0 ] && [ "$(uname -s)" != Linux ]; then
    echo "soakcheck: needs the Pi (live sensors). To test the script itself: tools/soakcheck.sh --fake --fast"
    exit 1
fi
bin=$repo/build
[ "$fake" -eq 1 ] && bin=$repo/build/fake
# inject.sh acts only on dskyd and its children, so another dskyd (the real
# soak) is the one thing that must not be running.
if pgrep -x dskyd >/dev/null; then
    echo "soakcheck: dskyd is already running (the real soak?). Stop it first." >&2
    exit 1
fi

top=$HOME/dsm/soakcheck
rm -rf "$top"
mkdir -p "$top/data" "$top/run" "$top/ctl"
log=$top/soak.log
store=$top/data/seg-000001.dsm
export SOAK_LOG=$log FAKE_CTL=$top/ctl
hb_every=$((5 * unit))

"$repo/build/dskyd" --bin "$bin" --data "$top/data" --run "$top/run" --hb-first "$unit" --hb-every "$hb_every" \
    2>>"$log" &
dskyd=$!
trap 'kill -TERM $dskyd 2>/dev/null; wait $dskyd 2>/dev/null' INT TERM
started=$(date +%s)
[ "$fake" -eq 1 ] && "$repo/tools/inject.sh" note "soakcheck --fake: FAKE CHILDREN, not the device" >/dev/null
echo "soakcheck: running $minutes min (1 min = $unit s), log $log"

# Sleeps until <minute> of the schedule.
at() {
    target=$((started + $1 * unit))
    now=$(date +%s)
    [ "$target" -gt "$now" ] && sleep $((target - now))
    return 0
}

fails=0
fail() { echo "  FAIL $*"; fails=$((fails + 1)); }
pass() { echo "  ok   $*"; }

# Waits up to <seconds> for <pattern> to appear in the log at least <n> times.
expect() {
    pattern=$1 n=$2 secs=$3 what=$4
    i=0
    while [ "$(grep -c -- "$pattern" "$log" || true)" -lt "$n" ]; do
        i=$((i + 1))
        if [ "$i" -gt "$secs" ]; then fail "$what (no '$pattern' x$n in ${secs}s)"; return; fi
        sleep 1
    done
    pass "$what"
}

expect "INFO started name=fusiond" 1 15 "everything started"
at 5;  "$repo/tools/inject.sh" kill9 cloudd >/dev/null
expect "WARN died name=cloudd" 1 10 "kill -9 cloudd detected"
expect "INFO started name=cloudd pid=[0-9]* run=1" 1 10 "cloudd restarted as run 1"
at 10; "$repo/tools/inject.sh" kill9 stored >/dev/null
expect "WARN died name=stored" 1 10 "kill -9 stored detected"
expect "INFO started name=stored pid=[0-9]* run=1" 1 10 "stored restarted"
[ "$fake" -eq 0 ] && expect "cloudd\[[0-9]*\] INFO stored_up" 1 15 "sensors reconnected to stored"
at 15; "$repo/tools/inject.sh" kill9 fusiond >/dev/null
expect "WARN died name=fusiond" 1 10 "kill -9 fusiond detected"
expect "INFO started name=fusiond pid=[0-9]* run=1" 1 10 "fusiond restarted"
# State lines already in the log don't count (there is one at every fusiond
# start): each check waits for a NEW one after its fault.
seen() { grep -c -- "$1" "$log" || true; }
to_unknown="fusiond\[[0-9]*\] INFO state from=[A-Z]* to=UNKNOWN"
from_unknown="fusiond\[[0-9]*\] INFO state from=UNKNOWN to="

at 20; before=$(seen "$to_unknown")
"$repo/tools/inject.sh" pause cloudd start >/dev/null
if [ "$fake" -eq 0 ]; then
    expect "$to_unknown" $((before + 1)) 120 "IR hung: fusiond degrades to UNKNOWN"
    if "$repo/build/dsq" status "$store" 2>/dev/null | grep -q "cloud  STALE"; then pass "dsq status shows cloud STALE"
    else fail "dsq status shows cloud STALE"; fi
fi
at 23; before=$(seen "$from_unknown")
"$repo/tools/inject.sh" pause cloudd end >/dev/null
[ "$fake" -eq 0 ] && expect "$from_unknown" $((before + 1)) 300 "IR back: the state recovers"

at "$minutes"
kill -TERM "$dskyd"
code=0
wait "$dskyd" || code=$?
trap - INT TERM
[ "$code" -eq 0 ] && pass "orderly stop: dskyd exit 0" || fail "orderly stop: dskyd exit $code"
expect "dskyd\[[0-9]*\] INFO stop uptime_s=" 1 1 "the log ends with stop"

echo "soakcheck: reading the log"
beats=$(grep -c "INFO hb name=dskyd" "$log" || true)
want=$((minutes / 5))
[ "$beats" -ge "$want" ] && pass "heartbeats: $beats (want >= $want)" || fail "heartbeats: $beats (want >= $want)"
died=$(grep -c "WARN died name=" "$log" || true)
[ "$died" -eq 3 ] && pass "exactly the 3 injected deaths" || fail "$died deaths, 3 injected"
grep -q "ERROR storm" "$log" && fail "a restart storm" || pass "no restart storm"
grep -q "ERROR absent" "$log" && fail "a sensor absent (check the wiring)" || pass "no sensor absent"
if [ "$fake" -eq 0 ]; then
    echo "soakcheck: resident memory (KiB), first and last heartbeat:"
    for p in stored skyd cloudd envd fusiond dskyd; do
        first=$(grep "INFO hb name=$p " "$log" | grep -o "rss_kib=[0-9-]*" | head -1 | cut -d= -f2)
        last=$(grep "INFO hb name=$p " "$log" | grep -o "rss_kib=[0-9-]*" | tail -1 | cut -d= -f2)
        echo "    $p: ${first:-?} -> ${last:-?}"
    done
    "$repo/build/dsq" dump "$store" | grep -E "seq gap|records;" | sed 's/^/    /'
fi

if [ "$fake" -eq 1 ]; then
    echo "soakcheck: FAKE CHILDREN: this tested the script, not the device."
fi
if [ "$fails" -eq 0 ]; then echo "soakcheck: PASS"; else echo "soakcheck: FAIL ($fails)"; fi
echo "soakcheck: log kept at $log"
[ "$fails" -eq 0 ]
