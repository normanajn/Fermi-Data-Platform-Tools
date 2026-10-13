#!/usr/bin/env bash
# stop-fdp-browser.sh - quit "FDP Browser" gracefully (AppleScript quit), then
# TERM/KILL if it is still running; optionally remove *.fdp-part files under --clean DIR.
# Usage: ./stop-fdp-browser.sh [--clean DIR] [--timeout SECONDS]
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
osascript -e 'tell application "FDP Browser" to quit' >/dev/null 2>&1 || true
for ((i = 0; i < TIMEOUT * 10; i++)); do pgrep -x "FDP Browser" >/dev/null || break; sleep 0.1; done
if pgrep -x "FDP Browser" >/dev/null; then
    pkill -TERM -x "FDP Browser"; sleep 2
    pkill -KILL -x "FDP Browser" 2>/dev/null && echo "killed FDP Browser"
fi
echo "FDP Browser stopped"
[[ -n $CLEAN ]] && find "$CLEAN" -name '*.fdp-part' -type f -print -delete
exit 0
