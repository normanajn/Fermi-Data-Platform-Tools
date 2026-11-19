#!/usr/bin/env bash
# package-macos.sh - build distributable packages of FDP Browser, the macOS
# app: an installer package (app + command-line tools), a disk image and a zip.
# See package-macos(1) and docs/INSTALL.md "macOS packages".
#
# The app is made self-contained:
#   Contents/MacOS/FDP Browser       SwiftUI app (xcodebuild Release)
#   Contents/Helpers/fdp-*           the CLIs from the CMake build
#   Contents/Helpers/htgettoken      PyInstaller one-file build of htgettoken
#   Contents/Frameworks/*.dylib      libfdp and every non-system library it,
#                                    the app and the CLIs need (Homebrew
#                                    curl/OpenSSL/Boost/yaml-cpp/XrdCl/libomp)
#                                    plus the dlopen()ed XRootD security
#                                    plugins, rewritten to @rpath by
#                                    scripts/bundle-dylibs.py
# LSMinimumSystemVersion is raised to the highest minimum macOS of the bundled
# libraries (Homebrew bottles target the build host's macOS).
#
# Installer package: two components (pkgbuild) combined by productbuild
# (packaging/macos/distribution.xml.in).  The app goes to /Applications; the
# CLI component stages symlinks /usr/local/bin/fdp-* -> the app's Helpers,
# fdp-uninstall, man pages and an example fdp.yaml, which its postinstall
# copies into /usr/local.
#
# Signing: with a Developer ID identity (--identity / FDP_SIGN_IDENTITY) every
# Mach-O is signed inside-out with the hardened runtime and a secure
# timestamp; with a notarytool keychain profile (--notary-profile /
# FDP_NOTARY_PROFILE) the zip, disk image and package are notarized and the
# tickets stapled.  Without an identity the bundle gets an ad-hoc signature
# (runs on this Mac; Gatekeeper rejects downloaded copies).
#
# Compatible with the macOS system bash (3.2).

set -euo pipefail
CDPATH=

PROG="package-macos.sh"
APP_NAME="FDP Browser"
BUNDLE_ID="io.github.normanajn.fdpbrowser"
ROOT="$(cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(tr -d ' \r\n' <"$ROOT/VERSION")"

usage() {
  cat <<'EOF'
Usage: scripts/package-macos.sh [options]

Create in the output directory (default dist/):
  FDP-Browser-VERSION-macos-ARCH.pkg   installer: FDP Browser.app in /Applications,
                                       fdp-* links, fdp-uninstall and man pages in /usr/local
  FDP-Browser-VERSION-macos-ARCH.dmg   the app plus an /Applications link
  FDP-Browser-VERSION-macos-ARCH.zip   the app (ditto)
  SHA256SUMS                           checksums of the above

Options:
  --build               build first: CMake Release tree (--cmake-build), the
                        Xcode Release app (--app) and the htgettoken helper
  --cmake-build DIR     CMake build tree with libfdp and the fdp-* tools
                        (default build/package)
  --app PATH            FDP Browser.app built against that tree (default
                        build/xcode-package/Build/Products/Release/FDP Browser.app)
  --htgettoken PATH     htgettoken helper executable (default
                        DIR/htgettoken-dist/htgettoken, built by --build)
  --xrootd-lib DIR      directory with the XRootD security plugins
                        libXrdSec*-N.so (default: from XrdCl in the build)
  -o, --output DIR      output directory (env FDP_DIST_DIR; default dist/)
  --formats LIST        comma separated subset of pkg,dmg,zip (default all)
  --identity NAME       codesign identity, e.g. "Developer ID Application:
                        Jane Doe (TEAMID)" (env FDP_SIGN_IDENTITY; default ad-hoc)
  --installer-identity NAME
                        productbuild identity, e.g. "Developer ID Installer:
                        Jane Doe (TEAMID)" (env FDP_INSTALLER_IDENTITY;
                        default: unsigned package)
  --notary-profile P    notarytool keychain profile (env FDP_NOTARY_PROFILE);
                        needs --identity, and --installer-identity for pkg
  --keep-stage          keep the staging directory and print its path
  --dry-run             print the signing/packaging commands instead of running them
  -h, --help            show this help
  -V, --version         show the version

Examples:
  scripts/package-macos.sh --build
  scripts/package-macos.sh --formats dmg
  FDP_SIGN_IDENTITY="Developer ID Application: Andrew Norman (H7PRZ8RA2Z)" \
  FDP_INSTALLER_IDENTITY="Developer ID Installer: Andrew Norman (H7PRZ8RA2Z)" \
  FDP_NOTARY_PROFILE=fdp-notary scripts/package-macos.sh --build
EOF
}

log()  { printf '==> %s\n' "$*"; }
warn() { printf '%s: warning: %s\n' "$PROG" "$*" >&2; }
die()  { printf '%s: error: %s\n' "$PROG" "$*" >&2; exit 1; }
usage_error() {
  printf '%s: %s\n' "$PROG" "$*" >&2
  printf "Try '%s --help' for more information.\n" "$PROG" >&2
  exit 2
}

# ------------------------------------------------------------------ options
BUILD=0
CMAKE_BUILD=""
APP=""
HTGETTOKEN=""
XRD_LIB=""
OUT="${FDP_DIST_DIR:-}"
FORMATS="pkg,dmg,zip"
IDENTITY="${FDP_SIGN_IDENTITY:-}"
INSTALLER_IDENTITY="${FDP_INSTALLER_IDENTITY:-}"
NOTARY="${FDP_NOTARY_PROFILE:-}"
KEEP=0
DRY_RUN=0

need_arg() { [ $# -ge 2 ] || usage_error "$1 requires an argument"; }
while [ $# -gt 0 ]; do
  case "$1" in
    --build) BUILD=1; shift ;;
    --cmake-build) need_arg "$@"; CMAKE_BUILD="$2"; shift 2 ;;
    --app) need_arg "$@"; APP="$2"; shift 2 ;;
    --htgettoken) need_arg "$@"; HTGETTOKEN="$2"; shift 2 ;;
    --xrootd-lib) need_arg "$@"; XRD_LIB="$2"; shift 2 ;;
    -o|--output) need_arg "$@"; OUT="$2"; shift 2 ;;
    --formats) need_arg "$@"; FORMATS="$2"; shift 2 ;;
    --identity) need_arg "$@"; IDENTITY="$2"; shift 2 ;;
    --installer-identity) need_arg "$@"; INSTALLER_IDENTITY="$2"; shift 2 ;;
    --notary-profile) need_arg "$@"; NOTARY="$2"; shift 2 ;;
    --keep-stage) KEEP=1; shift ;;
    -n|--dry-run) DRY_RUN=1; shift ;;
    -h|--help) usage; exit 0 ;;
    -V|--version) printf '%s %s\n' "$PROG" "$VERSION"; exit 0 ;;
    *) usage_error "unknown option '$1'" ;;
  esac
done

DO_PKG=0; DO_DMG=0; DO_ZIP=0
for f in ${FORMATS//,/ }; do
  case "$f" in
    pkg) DO_PKG=1 ;; dmg) DO_DMG=1 ;; zip) DO_ZIP=1 ;;
    *) usage_error "--formats: unknown format '$f' (expected pkg, dmg, zip)" ;;
  esac
done
[ $((DO_PKG + DO_DMG + DO_ZIP)) -gt 0 ] || usage_error "--formats: nothing to build"
[ -z "$NOTARY" ] || [ -n "$IDENTITY" ] ||
  usage_error "--notary-profile needs a Developer ID --identity (notarization rejects ad-hoc signatures)"
[ -z "$NOTARY" ] || [ "$DO_PKG" -eq 0 ] || [ -n "$INSTALLER_IDENTITY" ] ||
  usage_error "--notary-profile with the pkg format needs --installer-identity"
[ "$(uname -s)" = "Darwin" ] || die "packaging needs macOS (codesign, pkgbuild, hdiutil)"

abspath() { case "$1" in /*) printf '%s\n' "$1" ;; *) printf '%s/%s\n' "$PWD" "$1" ;; esac; }
CMAKE_BUILD="$(abspath "${CMAKE_BUILD:-$ROOT/build/package}")"
APP="$(abspath "${APP:-$ROOT/build/xcode-package/Build/Products/Release/$APP_NAME.app}")"
HTGETTOKEN="$(abspath "${HTGETTOKEN:-$CMAKE_BUILD/htgettoken-dist/htgettoken}")"
OUT="$(abspath "${OUT:-$ROOT/dist}")"
PKGRES="$ROOT/packaging/macos"
ICONSET="$ROOT/src/swift/FDPBrowser/Resources/Assets.xcassets/AppIcon.appiconset"
CLI_TOOLS="fdp-ls fdp-tree fdp-cd fdp-pwd fdp-get fdp-put fdp-cp fdp-rm fdp-mkdir fdp-stat fdp-tpc fdp-meta fdp-globus fdp-token fdp-diag"
PY="$ROOT/venv/bin/python"
[ -x "$PY" ] || PY="$(command -v python3)"

run() {
  if [ "$DRY_RUN" -eq 1 ]; then printf '+'; printf ' %q' "$@"; printf '\n'; else "$@"; fi
}

# Developer ID: hardened runtime + secure timestamp (required for
# notarization).  Ad-hoc: no hardened runtime, because library validation
# would reject the ad-hoc signed libraries (they carry no team identifier).
sign() { # PATH [extra codesign args]
  local path="$1"; shift
  local cmd=(codesign --force -s - "$@" "$path") out
  [ -z "$IDENTITY" ] || cmd=(codesign --force --options runtime --timestamp -s "$IDENTITY" "$@" "$path")
  if [ "$DRY_RUN" -eq 1 ]; then run "${cmd[@]}"; return; fi
  out="$("${cmd[@]}" 2>&1)" || { printf '%s\n' "$out" >&2; die "codesign failed for $path"; }
}

notarize() { # FILE
  log "notarizing $(basename "$1") (profile $NOTARY)"
  run xcrun notarytool submit "$1" --keychain-profile "$NOTARY" --wait
}

# -------------------------------------------------------------------- build
if [ "$BUILD" -eq 1 ]; then
  log "building libfdp and the fdp-* tools (CMake Release) in $CMAKE_BUILD"
  cmake -S "$ROOT" -B "$CMAKE_BUILD" -DCMAKE_BUILD_TYPE=Release -DFDP_BUILD_TESTS=OFF \
        -DFDP_BUILD_QT=OFF -DFDP_BUILD_PYTHON=OFF -DFDP_BUILD_CLI=ON >/dev/null
  cmake --build "$CMAKE_BUILD" -j "$(sysctl -n hw.ncpu)" >/dev/null

  log "building $APP_NAME.app (Xcode Release)"
  command -v xcodegen >/dev/null || die "xcodegen not found (brew install xcodegen)"
  (cd "$ROOT/src/swift" && xcodegen generate --quiet)
  xcodebuild -project "$ROOT/src/swift/FDPBrowser.xcodeproj" -scheme FDPBrowser -configuration Release \
             -derivedDataPath "$ROOT/build/xcode-package" FDP_BUILD_DIR="$CMAKE_BUILD" \
             MARKETING_VERSION="$VERSION" build -quiet

  log "building the htgettoken helper (PyInstaller one-file)"
  "$PY" -c 'import htgettoken' 2>/dev/null || die "htgettoken is not installed in $PY (./bootstrap.sh)"
  "$PY" -m PyInstaller --version >/dev/null 2>&1 || "$PY" -m pip install -q -r "$ROOT/packaging/macos/requirements.txt"
  "$PY" -m PyInstaller --onefile --name htgettoken --noconfirm --log-level WARN \
        --collect-submodules gssapi \
        --distpath "$CMAKE_BUILD/htgettoken-dist" --workpath "$CMAKE_BUILD/htgettoken-work" \
        --specpath "$CMAKE_BUILD/htgettoken-work" "$PKGRES/htgettoken-main.py"
fi

# ----------------------------------------------------------- input checks
[ -x "$APP/Contents/MacOS/$APP_NAME" ] || die "$APP not found (use --build or --app)"
[ -f "$CMAKE_BUILD/CMakeCache.txt" ] || die "$CMAKE_BUILD is not a CMake build tree (use --build or --cmake-build)"
for t in $CLI_TOOLS; do [ -x "$CMAKE_BUILD/$t" ] || die "$CMAKE_BUILD/$t missing (configure with FDP_BUILD_CLI=ON)"; done
[ -x "$HTGETTOKEN" ] || die "$HTGETTOKEN not found (use --build or --htgettoken)"
bid="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$APP/Contents/Info.plist")"
[ "$bid" = "$BUNDLE_ID" ] || die "$APP has bundle identifier '$bid', not $BUNDLE_ID"
appver="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$APP/Contents/Info.plist")"
[ "$appver" = "$VERSION" ] || warn "app version '$appver' differs from VERSION ($VERSION); rebuild with --build"

# XRootD security plugins are dlopen()ed by leaf name (libXrdSec-6.so, then
# libXrdSec<proto>-6.so); dyld searches the LC_RPATHs, so they go into
# Frameworks next to libXrdCl.
EXTRA=()
if otool -L "$CMAKE_BUILD/libfdp.dylib" | grep -q libXrdCl; then
  if [ -z "$XRD_LIB" ]; then
    xrdcl="$(otool -L "$CMAKE_BUILD/libfdp.dylib" | awk '/libXrdCl/ {print $1; exit}')"
    XRD_LIB="$(dirname "$(cd "$(dirname "$xrdcl")" && pwd -P)/$(basename "$xrdcl")")"
  fi
  for p in libXrdSec libXrdSecztn libXrdSecProt libXrdSecunix; do
    f="$(ls "$XRD_LIB/$p"-[0-9]*.so 2>/dev/null | head -1 || true)"
    [ -n "$f" ] || die "XRootD plugin $p-N.so not found in $XRD_LIB (use --xrootd-lib)"
    EXTRA+=(--extra "$f")
  done
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/fdp-package.XXXXXX")"
cleanup() { if [ "$KEEP" -eq 1 ]; then log "staging kept in $WORK"; else rm -rf "$WORK"; fi; }
trap cleanup EXIT

log "$APP_NAME $VERSION packages$([ "$DRY_RUN" -eq 0 ] || printf ' (dry run)')"
printf '    app        %s\n    cmake      %s\n    output     %s\n    signing    %s\n    installer  %s\n    notary     %s\n' \
  "$APP" "$CMAKE_BUILD" "$OUT" "${IDENTITY:-ad-hoc}" "${INSTALLER_IDENTITY:-unsigned}" "${NOTARY:-no}"

# -------------------------------------------------------------------- stage
STAGE="$WORK/stage"
SAPP="$STAGE/$APP_NAME.app"
mkdir -p "$STAGE"
ditto "$APP" "$SAPP"
rm -f "$SAPP/Contents/Frameworks"/libfdp*     # re-collected from the build tree below
mkdir -p "$SAPP/Contents/Helpers"
for t in $CLI_TOOLS; do cp "$CMAKE_BUILD/$t" "$SAPP/Contents/Helpers/$t"; done
cp "$HTGETTOKEN" "$SAPP/Contents/Helpers/htgettoken"
chmod 0755 "$SAPP/Contents/Helpers"/*
codesign --remove-signature "$SAPP/Contents/MacOS/$APP_NAME" 2>/dev/null || true

log "bundling libraries"
minos_line="$("$PY" "$ROOT/scripts/bundle-dylibs.py" "$SAPP" ${EXTRA[@]+"${EXTRA[@]}"} | tee /dev/stderr | tail -1)"
MINOS="$(printf '%s\n' "$minos_line" | sed -n 's/.*minimum macOS \([0-9.]*\).*/\1/p')"
[ -n "$MINOS" ] || die "could not determine the minimum macOS version"
case "$MINOS" in *.*) ;; *) MINOS="$MINOS.0" ;; esac
leaks=""
for f in "$SAPP/Contents/MacOS"/* "$SAPP/Contents/Helpers"/* "$SAPP/Contents/Frameworks"/*; do
  [ -L "$f" ] && continue
  bad="$(otool -L "$f" 2>/dev/null | tail -n +2 | awk '{print $1}' | grep -v -E '^(/usr/lib/|/System/|@rpath/)' || true)"
  [ -z "$bad" ] || leaks="$leaks$(basename "$f"): $(printf '%s ' $bad)
"
done
[ -z "$leaks" ] || die "references outside the bundle remain:
$leaks"
/usr/libexec/PlistBuddy -c "Set :LSMinimumSystemVersion $MINOS" "$SAPP/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $VERSION" "$SAPP/Contents/Info.plist"
ARCHS="$(lipo -archs "$SAPP/Contents/MacOS/$APP_NAME" | tr ' ' ',')"
for lib in "$SAPP/Contents/Frameworks"/*; do
  a="$(lipo -archs "$lib" 2>/dev/null | tr ' ' ',')"
  [ "$a" = "$ARCHS" ] || case ",$a," in *",$ARCHS,"*) ;; *) die "$(basename "$lib") is $a, the app is $ARCHS" ;; esac
done
case "$ARCHS" in arm64,x86_64|x86_64,arm64) ARCH_LABEL=universal ;; *) ARCH_LABEL="$ARCHS" ;; esac
printf '    minimum macOS %s, architectures %s\n' "$MINOS" "$ARCHS"

log "signing (${IDENTITY:-ad-hoc}, inside out)"
for f in "$SAPP/Contents/Frameworks"/*; do [ -L "$f" ] || sign "$f"; done
for t in $CLI_TOOLS; do sign "$SAPP/Contents/Helpers/$t"; done
sign "$SAPP/Contents/Helpers/htgettoken" --entitlements "$PKGRES/htgettoken.entitlements"
sign "$SAPP"
run codesign --verify --deep --strict "$SAPP"

log "smoke test of the staged bundle"
if [ "$DRY_RUN" -eq 0 ]; then
  env -i HOME="$HOME" PATH=/usr/bin:/bin "$SAPP/Contents/Helpers/fdp-ls" --version >/dev/null ||
    die "Helpers/fdp-ls does not start"
  env -i HOME="$HOME" PATH=/usr/bin:/bin "$SAPP/Contents/Helpers/htgettoken" --version >/dev/null ||
    die "Helpers/htgettoken does not start"
  # libfdp must pick the bundled htgettoken when none is on PATH.
  env -i HOME="$HOME" PATH=/usr/bin:/bin "$SAPP/Contents/Helpers/fdp-diag" --json 2>/dev/null |
    "$PY" -c 'import json, sys
c = [x for x in json.load(sys.stdin) if x["name"] == "htgettoken"]
sys.exit(0 if c and c[0]["status"].lower() == "ok" and "Helpers/htgettoken" in c[0]["detail"] else 1)' ||
    die "fdp-diag does not find Helpers/htgettoken"
fi

NAME="FDP-Browser-$VERSION-macos-$ARCH_LABEL"
mkdir -p "$OUT"
PRODUCTS=()

# ---------------------------------------------------------------------- zip
if [ "$DO_ZIP" -eq 1 ]; then
  ZIP="$OUT/$NAME.zip"
  log "creating $(basename "$ZIP")"
  run rm -f "$ZIP"
  run ditto -c -k --sequesterRsrc --keepParent "$SAPP" "$ZIP"
  if [ -n "$NOTARY" ]; then
    notarize "$ZIP"
    run xcrun stapler staple "$SAPP"
    run rm -f "$ZIP"
    run ditto -c -k --sequesterRsrc --keepParent "$SAPP" "$ZIP"   # with the stapled ticket
  fi
  PRODUCTS+=("$ZIP")
fi

# ---------------------------------------------------------------------- dmg
if [ "$DO_DMG" -eq 1 ]; then
  DMG="$OUT/$NAME.dmg"
  DMGSRC="$WORK/dmg"
  log "creating $(basename "$DMG")"
  mkdir -p "$DMGSRC"
  ditto "$SAPP" "$DMGSRC/$APP_NAME.app"
  ln -s /Applications "$DMGSRC/Applications"
  RWDMG="$WORK/$NAME-rw.dmg"
  run hdiutil create -quiet -volname "$APP_NAME $VERSION" -srcfolder "$DMGSRC" \
      -fs HFS+ -format UDRW -ov "$RWDMG"
  VOLICON="$SAPP/Contents/Resources/AppIcon.icns"
  if [ "$DRY_RUN" -eq 0 ] && [ -f "$VOLICON" ] && command -v SetFile >/dev/null 2>&1; then
    MNT="$WORK/dmg-mount"
    mkdir -p "$MNT"
    hdiutil attach -quiet -nobrowse -noautoopen -readwrite -mountpoint "$MNT" "$RWDMG"
    cp "$VOLICON" "$MNT/.VolumeIcon.icns"
    SetFile -c icnC "$MNT/.VolumeIcon.icns"
    SetFile -a C "$MNT"
    hdiutil detach -quiet "$MNT"
  fi
  run rm -f "$DMG"
  run hdiutil convert -quiet "$RWDMG" -format UDZO -imagekey zlib-level=9 -ov -o "$DMG"
  [ -z "$IDENTITY" ] || run codesign --force --timestamp -s "$IDENTITY" "$DMG"
  if [ -n "$NOTARY" ]; then
    notarize "$DMG"
    run xcrun stapler staple "$DMG"
  fi
  PRODUCTS+=("$DMG")
fi

# ---------------------------------------------------------------------- pkg
if [ "$DO_PKG" -eq 1 ]; then
  PKG="$OUT/$NAME.pkg"
  PKGW="$WORK/pkg"
  log "creating $(basename "$PKG")"
  mkdir -p "$PKGW/app-root" "$PKGW/cli-root/usr-local/bin" "$PKGW/cli-root/usr-local/share/man/man1" \
           "$PKGW/cli-root/usr-local/share/fdp" "$PKGW/resources" "$PKGW/scripts-cli"
  ditto "$SAPP" "$PKGW/app-root/$APP_NAME.app"
  run pkgbuild --quiet --root "$PKGW/app-root" \
      --component-plist "$PKGRES/app-component.plist" \
      --identifier "$BUNDLE_ID.app" --version "$VERSION" \
      --install-location /Applications "$PKGW/FDPBrowser-app.pkg"

  for t in $CLI_TOOLS; do
    ln -s "/Applications/$APP_NAME.app/Contents/Helpers/$t" "$PKGW/cli-root/usr-local/bin/$t"
    install -m 0644 "$ROOT/man/man1/$t.1" "$PKGW/cli-root/usr-local/share/man/man1/$t.1"
  done
  install -m 0644 "$ROOT/man/man1/fdp-browser.1" "$PKGW/cli-root/usr-local/share/man/man1/fdp-browser.1"
  mkdir -p "$PKGW/cli-root/usr-local/share/man/man7" "$PKGW/cli-root/usr-local/share/zsh/site-functions" \
           "$PKGW/cli-root/usr-local/share/bash-completion/completions"
  install -m 0644 "$ROOT/man/man7/fdp-completion.7" "$PKGW/cli-root/usr-local/share/man/man7/fdp-completion.7"
  install -m 0644 "$ROOT/completions/zsh/_fdp" "$PKGW/cli-root/usr-local/share/zsh/site-functions/_fdp"
  for t in $CLI_TOOLS; do
    install -m 0644 "$ROOT/completions/bash/fdp" "$PKGW/cli-root/usr-local/share/bash-completion/completions/$t"
  done
  install -m 0644 "$ROOT/config/fdp.yaml" "$PKGW/cli-root/usr-local/share/fdp/fdp.yaml"
  install -m 0755 "$PKGRES/fdp-uninstall" "$PKGW/cli-root/usr-local/bin/fdp-uninstall"
  install -m 0644 "$ROOT/man/man1/fdp-uninstall.1" "$PKGW/cli-root/usr-local/share/man/man1/fdp-uninstall.1"
  sed "s/@VERSION@/$VERSION/g" "$PKGRES/scripts-cli/postinstall" >"$PKGW/scripts-cli/postinstall"
  chmod 0755 "$PKGW/scripts-cli/postinstall"
  run pkgbuild --quiet --root "$PKGW/cli-root" --scripts "$PKGW/scripts-cli" \
      --identifier "$BUNDLE_ID.cli" --version "$VERSION" \
      --install-location "/Library/Application Support/$APP_NAME" "$PKGW/FDPBrowser-cli.pkg"

  subst() { sed -e "s/@VERSION@/$VERSION/g" -e "s/@MINOS@/$MINOS/g" -e "s/@ARCHS@/$ARCHS/g" \
                -e "s/@APP_PKG@/FDPBrowser-app.pkg/" -e "s/@CLI_PKG@/FDPBrowser-cli.pkg/" "$1"; }
  subst "$PKGRES/distribution.xml.in" >"$PKGW/distribution.xml"
  for page in welcome.html conclusion.html; do subst "$PKGRES/$page" >"$PKGW/resources/$page"; done
  sips -Z 144 "$ICONSET/icon_128x128@2x.png" --out "$PKGW/resources/background.png" >/dev/null
  sign_args=()
  [ -z "$INSTALLER_IDENTITY" ] || sign_args=(--sign "$INSTALLER_IDENTITY" --timestamp)
  run rm -f "$PKG"
  run productbuild --quiet --distribution "$PKGW/distribution.xml" \
      --resources "$PKGW/resources" --package-path "$PKGW" \
      ${sign_args[@]+"${sign_args[@]}"} "$PKG"
  if [ -n "$NOTARY" ]; then
    notarize "$PKG"
    run xcrun stapler staple "$PKG"
  fi
  PRODUCTS+=("$PKG")
fi

# ---------------------------------------------------------------- checksums
if [ "$DRY_RUN" -eq 0 ]; then
  (cd "$OUT" && for p in "${PRODUCTS[@]}"; do shasum -a 256 "$(basename "$p")"; done) >"$OUT/SHA256SUMS"
fi

log "done"
for p in "${PRODUCTS[@]}"; do printf '    %s\n' "$p"; done
if [ -z "$IDENTITY" ]; then
  printf '    note: ad-hoc signed, not notarized: Gatekeeper blocks copies downloaded on other Macs\n'
elif [ -z "$NOTARY" ]; then
  printf '    note: signed but not notarized; pass --notary-profile for distribution\n'
fi
if [ "$DO_PKG" -eq 1 ] && [ -z "$INSTALLER_IDENTITY" ]; then
  printf '    note: the installer package is unsigned; pass --installer-identity to sign it\n'
fi
