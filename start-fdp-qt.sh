#!/usr/bin/env bash
# start-fdp-qt.sh - build (if needed) and launch the fdp-qt GUI.
# Creates/updates venv/ (htgettoken) on first use.  Extra arguments go to fdp-qt
# (e.g. --remote /amsc/dune --local ~/data).  Environment: BUILD_DIR (default build).
set -euo pipefail
cd "$(dirname "$0")"
BUILD_DIR="${BUILD_DIR:-build}"
case "$(uname -s)" in
    Darwin) EXE="$BUILD_DIR/src/cpp/qt/fdp-qt.app/Contents/MacOS/fdp-qt" ;;
    *) EXE="$BUILD_DIR/src/cpp/qt/fdp-qt" ;;
esac
if [[ ! -x $EXE ]]; then
    echo "==> fdp-qt not built yet; running bootstrap with --with-qt"
    ./bootstrap.sh --with-qt --build-dir "$BUILD_DIR" --no-tests
else
    cmake --build "$BUILD_DIR" -j "$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)" --target fdp-qt >/dev/null
fi
# htgettoken from the project venv
export PATH="$PWD/venv/bin:$PATH"
mkdir -p "${TMPDIR:-/tmp}"
PIDFILE="${TMPDIR:-/tmp}/fdp-qt.$(id -u).pid"
LOG="${TMPDIR:-/tmp}/fdp-qt.$(id -u).log"
# Detach from the terminal: GUI output goes to a log file.
nohup "$EXE" "$@" >"$LOG" 2>&1 </dev/null &
echo $! > "$PIDFILE"
echo "fdp-qt started (pid $(cat "$PIDFILE"), log $LOG); stop with ./stop-fdp-qt.sh"
