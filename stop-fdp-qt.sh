#!/usr/bin/env bash
# stop-fdp-qt.sh - stop fdp-qt cleanly (TERM, then KILL after a grace period)
# and remove its pid file and leftover *.fdp-part files under --clean DIR.
# Usage: ./stop-fdp-qt.sh [--clean DIR] [--timeout SECONDS]
set -uo pipefail
CLEAN="" TIMEOUT=10
while [[ $# -gt 0 ]]; do
    case "$1" in
        --clean) CLEAN="$2"; shift ;;
        --timeout) TIMEOUT="$2"; shift ;;
        -h|--help) sed -n '2,4p' "$0"; exit 0 ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
    shift
done
PIDFILE="${TMPDIR:-/tmp}/fdp-qt.$(id -u).pid"
PIDS=""
[[ -f $PIDFILE ]] && PIDS="$(cat "$PIDFILE")"
PIDS="$PIDS $(pgrep -u "$(id -u)" -x fdp-qt 2>/dev/null || true)"
# A pid file left behind when fdp-qt exited on its own may name a PID that
# now belongs to another process: only signal our own fdp-qt.
is_fdp_qt() {
    local comm uid
    comm="$(ps -o comm= -p "$1" 2>/dev/null)" || return 1
    uid="$(ps -o uid= -p "$1" 2>/dev/null | tr -d ' ')"
    [[ ${comm##*/} == fdp-qt && $uid == "$(id -u)" ]]
}
SEEN=" "
for pid in $PIDS; do
    [[ $SEEN == *" $pid "* ]] && continue
    SEEN="$SEEN$pid "
    if ! is_fdp_qt "$pid"; then
        echo "pid $pid is not a running fdp-qt of this user; not signalled"
        continue
    fi
    kill -TERM "$pid" 2>/dev/null || continue
    for ((i = 0; i < TIMEOUT * 10; i++)); do kill -0 "$pid" 2>/dev/null || break; sleep 0.1; done
    kill -0 "$pid" 2>/dev/null && { echo "fdp-qt $pid did not exit; killing"; kill -KILL "$pid"; }
    echo "stopped fdp-qt $pid"
done
rm -f "$PIDFILE"
if [[ -n $CLEAN ]]; then
    find "$CLEAN" -name '*.fdp-part' -type f -print -delete
fi
