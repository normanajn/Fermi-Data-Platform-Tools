#!/usr/bin/env bash
# bootstrap.sh - set up Fermi Data Platform Tools on macOS or Linux:
# system packages, Python venv (venv/), CMake build (build/) and tests.
# Usage: ./bootstrap.sh [options]   (see --help)
set -euo pipefail

usage() {
    cat <<USAGE
Usage: $0 [options]

  --install-deps        install system packages (brew / dnf / apt; uses sudo on Linux)
  --no-build            only set up the venv
  --with-qt             build the Qt GUI (fdp-qt)
  --no-xrootd           build without the XRootD backend
  --debug               Debug build type (default RelWithDebInfo)
  --build-dir DIR       build directory (default: build)
  --htgettoken-src DIR  install htgettoken from this checkout instead of PyPI
  --qt-prefix DIR       Qt 6 installation (default: brew qtbase, else newest ~/Qt/6.*/{macos,gcc_64})
  --aqt-qt VERSION      download Qt VERSION into ~/Qt with aqtinstall (no system packages touched)
  --fresh               discard the CMake cache before configuring
  --no-tests            do not run ctest after building
  -h, --help            this help

Environment: PYTHON (interpreter for the venv, default python3), CMAKE_ARGS (extra cmake arguments).
USAGE
}

INSTALL_DEPS=0 BUILD=1 WITH_QT=OFF XROOTD=ON BUILD_TYPE=RelWithDebInfo BUILD_DIR=build HTG_SRC="" FRESH="" TESTS=1
QT_PREFIX="" AQT_QT=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --install-deps) INSTALL_DEPS=1 ;;
        --no-build) BUILD=0 ;;
        --with-qt) WITH_QT=ON ;;
        --no-xrootd) XROOTD=OFF ;;
        --debug) BUILD_TYPE=Debug ;;
        --build-dir) BUILD_DIR="$2"; shift ;;
        --htgettoken-src) HTG_SRC="$2"; shift ;;
        --fresh) FRESH="--fresh" ;;
        --qt-prefix) QT_PREFIX="$2"; WITH_QT=ON; shift ;;
        --aqt-qt) AQT_QT="$2"; WITH_QT=ON; shift ;;
        --no-tests) TESTS=0 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
    shift
done

cd "$(dirname "$0")"
OS="$(uname -s)"
PYTHON="${PYTHON:-python3}"

install_deps() {
    case "$OS" in
        Darwin)
            command -v brew >/dev/null || { echo "Homebrew is required: https://brew.sh" >&2; exit 1; }
            local pkgs=(cmake boost yaml-cpp openssl@3 cppunit pkg-config libomp pybind11)
            [[ $XROOTD == ON ]] && pkgs+=(xrootd)
            # qtbase conflicts with a linked qt@5; use --aqt-qt in that case.
            if [[ $WITH_QT == ON && -z $AQT_QT && -z $QT_PREFIX ]]; then
                if brew list --versions qt@5 >/dev/null 2>&1 && [[ -L "$(brew --prefix)/bin/qmake" ]]; then
                    echo "note: qt@5 is linked; not installing qtbase (use --aqt-qt 6.11.3 for a private Qt 6)" >&2
                else
                    pkgs+=(qtbase)
                fi
            fi
            brew install "${pkgs[@]}"
            ;;
        Linux)
            if command -v dnf >/dev/null; then
                local pkgs=(gcc-c++ cmake make libcurl-devel openssl-devel boost-devel boost-json yaml-cpp-devel cppunit-devel
                            pkgconf-pkg-config python3-devel pybind11-devel krb5-devel)
                [[ $XROOTD == ON ]] && pkgs+=(xrootd-client-devel)
                [[ $WITH_QT == ON ]] && pkgs+=(qt6-qtbase-devel)
                sudo dnf install -y "${pkgs[@]}"
            elif command -v apt-get >/dev/null; then
                local pkgs=(g++ cmake make libcurl4-openssl-dev libssl-dev libboost-all-dev libyaml-cpp-dev
                            libcppunit-dev pkg-config python3-dev python3-venv pybind11-dev libkrb5-dev)
                [[ $XROOTD == ON ]] && pkgs+=(xrootd-client-devel libxrootd-client-dev)
                [[ $WITH_QT == ON ]] && pkgs+=(qt6-base-dev)
                sudo apt-get update && sudo apt-get install -y "${pkgs[@]}" || {
                    echo "note: some packages (xrootd) may not exist on this distribution; rerun with --no-xrootd" >&2; exit 1; }
            else
                echo "unsupported Linux package manager; install the dependencies listed in docs/INSTALL.md" >&2
                exit 1
            fi
            ;;
        *) echo "unsupported OS $OS (use bootstrap.ps1 on Windows)" >&2; exit 1 ;;
    esac
}

[[ $INSTALL_DEPS == 1 ]] && install_deps

# ---- Python virtual environment
if [[ ! -x venv/bin/python ]]; then
    echo "==> creating venv/ with $PYTHON"
    "$PYTHON" -m venv venv
fi
venv/bin/python -m pip install -q --upgrade pip
venv/bin/python -m pip install -q --upgrade -r requirements.txt
if [[ -n $HTG_SRC ]]; then
    venv/bin/python -m pip install -q --upgrade "$HTG_SRC"
fi
echo "==> venv ready: $(venv/bin/python --version), htgettoken $(venv/bin/htgettoken --version 2>&1 | tail -1)"

[[ $BUILD == 0 ]] && exit 0

# ---- Qt 6 location
if [[ -n $AQT_QT ]]; then
    venv/bin/python -m pip install -q aqtinstall
    case "$OS" in
        Darwin) venv/bin/aqt install-qt mac desktop "$AQT_QT" clang_64 -O "$HOME/Qt"; QT_PREFIX="$HOME/Qt/$AQT_QT/macos" ;;
        Linux) venv/bin/aqt install-qt linux desktop "$AQT_QT" linux_gcc_64 -O "$HOME/Qt"; QT_PREFIX="$HOME/Qt/$AQT_QT/gcc_64" ;;
    esac
fi
if [[ $WITH_QT == ON && -z $QT_PREFIX ]]; then
    if [[ $OS == Darwin ]] && brew list --versions qtbase >/dev/null 2>&1; then
        QT_PREFIX="$(brew --prefix qtbase)"
    else
        QT_PREFIX="$(ls -d "$HOME"/Qt/6.*/{macos,gcc_64} 2>/dev/null | sort -V | tail -1 || true)"
    fi
fi

# ---- CMake build
CMAKE_OPTS=(-DCMAKE_BUILD_TYPE="$BUILD_TYPE" -DFDP_WITH_XROOTD="$XROOTD" -DFDP_BUILD_QT="$WITH_QT"
            -DFDP_BUILD_PYTHON=ON -DPython3_EXECUTABLE="$PWD/venv/bin/python"
            -Dpybind11_DIR="$(venv/bin/python -m pybind11 --cmakedir)")
if [[ $OS == Darwin ]]; then
    CMAKE_OPTS+=(-DOpenSSL_ROOT_DIR="$(brew --prefix openssl@3 2>/dev/null || true)")
fi
[[ -n $QT_PREFIX ]] && CMAKE_OPTS+=(-DCMAKE_PREFIX_PATH="$QT_PREFIX")
echo "==> configuring $BUILD_DIR/"
# shellcheck disable=SC2086
cmake $FRESH -S . -B "$BUILD_DIR" "${CMAKE_OPTS[@]}" ${CMAKE_ARGS:-}
JOBS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
cmake --build "$BUILD_DIR" -j "$JOBS"
if [[ $TESTS == 1 ]]; then
    ctest --test-dir "$BUILD_DIR" --output-on-failure
fi
cat <<DONE

Done.  Try:
  $BUILD_DIR/fdp-diag
  $BUILD_DIR/fdp-ls -l /amsc/public
  source venv/bin/activate && $BUILD_DIR/fdp-token get --role duneread
Python: PYTHONPATH=$BUILD_DIR/python venv/bin/python -c 'import fdptools; print(fdptools.__version__)'
DONE
