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
  --no-xrootd           build without the XRootD backend
  --debug               Debug build type (default RelWithDebInfo)
  --build-dir DIR       build directory (default: build)
  --htgettoken-src DIR  install htgettoken from this checkout instead of PyPI
  --fresh               discard the CMake cache before configuring
  --no-tests            do not run ctest after building
  -h, --help            this help

Environment: PYTHON (interpreter for the venv, default python3), CMAKE_ARGS (extra cmake arguments).
USAGE
}

INSTALL_DEPS=0 BUILD=1 XROOTD=ON BUILD_TYPE=RelWithDebInfo BUILD_DIR=build HTG_SRC="" FRESH="" TESTS=1
while [[ $# -gt 0 ]]; do
    case "$1" in
        --install-deps) INSTALL_DEPS=1 ;;
        --no-build) BUILD=0 ;;
        --no-xrootd) XROOTD=OFF ;;
        --debug) BUILD_TYPE=Debug ;;
        --build-dir) BUILD_DIR="$2"; shift ;;
        --htgettoken-src) HTG_SRC="$2"; shift ;;
        --fresh) FRESH="--fresh" ;;
        --with-qt|--qt-prefix|--aqt-qt)
            echo "$1: the GUIs moved to https://github.com/normanajn/Fermi-Data-Platform-GUI" >&2; exit 2 ;;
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
            brew install "${pkgs[@]}"
            ;;
        Linux)
            if command -v dnf >/dev/null; then
                local pkgs=(gcc-c++ cmake make libcurl-devel openssl-devel boost-devel boost-json yaml-cpp-devel cppunit-devel
                            pkgconf-pkg-config python3-devel pybind11-devel krb5-devel)
                [[ $XROOTD == ON ]] && pkgs+=(xrootd-client-devel)
                sudo dnf install -y "${pkgs[@]}"
            elif command -v apt-get >/dev/null; then
                local pkgs=(g++ cmake make libcurl4-openssl-dev libssl-dev libboost-all-dev libyaml-cpp-dev
                            libcppunit-dev pkg-config python3-dev python3-venv pybind11-dev libkrb5-dev)
                [[ $XROOTD == ON ]] && pkgs+=(xrootd-client-devel libxrootd-client-dev)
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
# The upstream distribution "htgettoken" installs the same files as ours.
if venv/bin/python -m pip show -q htgettoken 2>/dev/null; then
    venv/bin/python -m pip uninstall -q -y htgettoken Fermi-Data-Platform-htgettoken 2>/dev/null
fi
venv/bin/python -m pip install -q --upgrade -r requirements.txt
if [[ -n $HTG_SRC ]]; then
    venv/bin/python -m pip install -q --upgrade "$HTG_SRC"
fi
echo "==> venv ready: $(venv/bin/python --version), htgettoken $(venv/bin/htgettoken --version 2>&1 | tail -1)"

[[ $BUILD == 0 ]] && exit 0

# ---- CMake build
CMAKE_OPTS=(-DCMAKE_BUILD_TYPE="$BUILD_TYPE" -DFDP_WITH_XROOTD="$XROOTD"
            -DFDP_BUILD_PYTHON=ON -DPython3_EXECUTABLE="$PWD/venv/bin/python"
            -Dpybind11_DIR="$(venv/bin/python -m pybind11 --cmakedir)")
if [[ $OS == Darwin ]]; then
    CMAKE_OPTS+=(-DOpenSSL_ROOT_DIR="$(brew --prefix openssl@3 2>/dev/null || true)")
fi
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
