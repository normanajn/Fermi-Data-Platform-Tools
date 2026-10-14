#!/usr/bin/env bash
# start-fdp-browser.sh - build (if needed) and launch the native macOS app "FDP Browser".
# Builds libfdp with CMake (build/), generates the Xcode project with XcodeGen,
# builds the app into build/xcode and opens it.  Extra arguments go to the app
# (--path /amsc/dune, --select NAME).  macOS 14+, Xcode 16+, xcodegen.
set -euo pipefail
cd "$(dirname "$0")"
[[ "$(uname -s)" == Darwin ]] || { echo "FDP Browser is macOS-only; use ./start-fdp-qt.sh" >&2; exit 1; }
BUILD_DIR="${BUILD_DIR:-build}"
CONFIG="${CONFIG:-Release}"
if [[ ! -f $BUILD_DIR/CMakeCache.txt ]]; then
    ./bootstrap.sh --build-dir "$BUILD_DIR" --no-tests
fi
cmake --build "$BUILD_DIR" --target fdp -j "$(sysctl -n hw.ncpu)" >/dev/null
command -v xcodegen >/dev/null || brew install xcodegen
(cd src/swift && xcodegen generate --quiet)
xcodebuild -project src/swift/FDPBrowser.xcodeproj -scheme FDPBrowser -configuration "$CONFIG" \
           -derivedDataPath "$BUILD_DIR/xcode" FDP_BUILD_DIR="$PWD/$BUILD_DIR" build -quiet
APP="$BUILD_DIR/xcode/Build/Products/$CONFIG/FDP Browser.app"
# Apps started by LaunchServices do not inherit the shell's PATH: pass it so
# libfdp finds htgettoken in venv/ for token refreshes and logins.
open --env "PATH=$PWD/venv/bin:$PATH" "$APP" --args "$@"
echo "started $APP; stop with ./stop-fdp-browser.sh"
