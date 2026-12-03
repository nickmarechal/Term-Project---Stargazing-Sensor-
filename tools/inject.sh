#!/bin/sh
# Injects a fault into the running system and writes it into the soak log
# FIRST, marked PROVOKED, in the same format as every other line, so the log
# reads: fault, detection, recovery. docs/d3-plan.md, "The soak".
#
#   tools/inject.sh kill9 <stored|skyd|cloudd|envd|fusiond|dskyd>
#   tools/inject.sh unplug <skyd|cloudd|envd> start|end    (you pull the wire)
#   tools/inject.sh note "<text>"
#
# The log is $SOAK_LOG, or ~/dsm/log/soak.log. A test/debugging tool: never
# started by the device itself.
set -eu

log=${SOAK_LOG:-$HOME/dsm/log/soak.log}

usage() {
    echo "usage: inject.sh kill9 <program> | unplug <sensor> start|end | note <text>" >&2
    exit 1
}

# One line in log.c's format: <ISO time> <monotonic s> <proc>[pid] LEVEL event k=v
line() {
    when=$(date +%Y-%m-%dT%H:%M:%S%z)
    if [ -r /proc/uptime ]; then
        mono=$(cut -d' ' -f1 /proc/uptime)    # seconds since boot, as CLOCK_MONOTONIC on the Pi
    else
        mono=-
    fi
    printf '%s %s inject[%s] %s\n' "$when" "$mono" "$$" "$*" >> "$log"
}

[ $# -ge 1 ] || usage
case "$1" in
kill9)
    [ $# -eq 2 ] || usage
    case "$2" in stored|skyd|cloudd|envd|fusiond|dskyd) ;; *) usage ;; esac
    # pgrep -x matches the exact process name, never a command line (pkill -f
    # once matched our own shell and killed the session).
    pids=$(pgrep -x "$2" || true)
    count=$(printf '%s\n' "$pids" | grep -c . || true)
    if [ "$count" -ne 1 ]; then
        echo "inject.sh: $count processes named $2; expected exactly 1" >&2
        exit 1
    fi
    line "WARN PROVOKED fault=kill9 target=$2 pid=$pids"
    kill -9 "$pids"
    echo "PROVOKED: kill -9 $2 (pid $pids), logged to $log"
    ;;
unplug)
    [ $# -eq 3 ] || usage
    case "$2" in skyd|cloudd|envd) ;; *) usage ;; esac
    case "$3" in start|end) ;; *) usage ;; esac
    line "WARN PROVOKED fault=unplug target=$2 phase=$3"
    echo "PROVOKED: unplug $2 $3, logged to $log. Now pull (or replug) the wire."
    ;;
note)
    [ $# -eq 2 ] || usage
    line "INFO PROVOKED note=\"$2\""
    ;;
*)
    usage
    ;;
esac
