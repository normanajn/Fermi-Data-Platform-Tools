#!/usr/bin/env bash
# build-deps.sh - static C++ dependencies of the wheels, built with vcpkg at a
# fixed version.  Run by cibuildwheel (before-all), see docs/PYPI.md.
# Linux: in the manylinux container, also installs what the build needs.
set -euo pipefail
VCPKG_TAG=2026.10.16
here="$(cd "$(dirname "$0")" && pwd)"
pkgs=(boost-json boost-program-options boost-property-tree yaml-cpp openssl)

case "$(uname -s)" in
  Linux)
    root=/opt/vcpkg
    # krb5-devel: the test environment compiles gssapi (a dependency of
    # htgettoken without Linux wheels).
    dnf install -y -q zip unzip tar git perl-IPC-Cmd perl-Time-Piece kernel-headers krb5-devel
    case "$(uname -m)" in x86_64) triplet=x64-linux ;; aarch64)   # vcpkg downloads no tools for this platform
        triplet=arm64-linux; export VCPKG_FORCE_SYSTEM_BINARIES=1
        /opt/python/cp312-cp312/bin/python -m pip install -q ninja
        ln -sf /opt/python/cp312-cp312/bin/ninja /usr/local/bin/ninja ;;
    esac
    pkgs+=("curl[core,openssl,http2]") ;;
  Darwin)   # libcurl comes from macOS
    root="$HOME/fdp-vcpkg"; triplet=arm64-osx-wheel ;;
  *)        # Windows (Git bash)
    root=/c/fdp-vcpkg; triplet=x64-windows-static
    pkgs+=(curl) ;;
esac
[ -d "$root/.git" ] || git clone -q --depth 1 --branch "$VCPKG_TAG" https://github.com/microsoft/vcpkg "$root"
case "$(uname -s)" in
  Linux|Darwin) "$root/bootstrap-vcpkg.sh" -disableMetrics ;;
  *) (cd "$root" && cmd //c bootstrap-vcpkg.bat -disableMetrics) ;;
esac
"$root/vcpkg" install --triplet "$triplet" --host-triplet "$triplet" --overlay-triplets="$here/triplets" \
    --clean-after-build "${pkgs[@]}"
