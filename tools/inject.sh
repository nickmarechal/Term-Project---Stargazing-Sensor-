#!/bin/sh
# Injects a fault into the running system and writes it into the soak log
# FIRST, marked PROVOKED, in the same format as every other line, so the log
# reads: fault, detection, recovery. docs/d3-plan.md, "The soak".
#
#   tools/inject.sh kill9 <stored|skyd|cloudd|envd|fusiond|dskyd>
#   tools/inject.sh unplug <skyd|cloudd|envd> start|end    (you pull the wire)
#   tools/inject.sh pause <program> start|end    (SIGSTOP / SIGCONT: a hang)
#   tools/inject.sh note "<text>"
#
# The log is $SOAK_LOG, or ~/dsm/log/soak.log. A test/debugging tool: never
# started by the device itself.
set -eu

log=${SOAK_LOG:-$HOME/dsm/log/soak.log}

usage() {
    echo "usage: inject.sh kill9 <program> | unplug <sensor> start|end | pause <program> start|end | note <text>" >&2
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

# How many PIDs are in a pgrep answer.
count_of() {
    printf '%s\n' "$1" | grep -c . || true
}

# The one process to act on, or exit. Only ever dskyd itself or one of
# dskyd's own children: a name alone is not enough (macOS runs its own iCloud
# daemon called "cloudd", and a stray copy of ours could run anywhere). pgrep -x
# matches the process name, never a command line (pkill -f once matched our
# own shell and killed the session).
one_pid() {
    dskyd=$(pgrep -x dskyd || true)
    if [ "$(count_of "$dskyd")" -ne 1 ]; then
        echo "inject.sh: $(count_of "$dskyd") dskyd processes; expected exactly 1" >&2
        exit 1
    fi
    if [ "$1" = dskyd ]; then
        echo "$dskyd"
        return
    fi
    pids=$(pgrep -P "$dskyd" -x "$1" || true)
    if [ "$(count_of "$pids")" -ne 1 ]; then
        echo "inject.sh: $(count_of "$pids") children of dskyd named $1; expected exactly 1" >&2
        exit 1
    fi
    echo "$pids"
}

[ $# -ge 1 ] || usage
case "$1" in
kill9)
    [ $# -eq 2 ] || usage
    case "$2" in stored|skyd|cloudd|envd|fusiond|dskyd) ;; *) usage ;; esac
    pid=$(one_pid "$2")
    line "WARN PROVOKED fault=kill9 target=$2 pid=$pid"
    kill -9 "$pid"
    echo "PROVOKED: kill -9 $2 (pid $pid), logged to $log"
    ;;
pause)
    [ $# -eq 3 ] || usage
    case "$2" in stored|skyd|cloudd|envd|fusiond) ;; *) usage ;; esac
    case "$3" in start|end) ;; *) usage ;; esac
    pid=$(one_pid "$2")
    line "WARN PROVOKED fault=pause target=$2 pid=$pid phase=$3"
    if [ "$3" = start ]; then kill -STOP "$pid"; else kill -CONT "$pid"; fi
    echo "PROVOKED: pause $2 $3 (pid $pid), logged to $log"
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
