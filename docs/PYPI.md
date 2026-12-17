# The PyPI package

Distribution **Fermi-Data-Platform-Tools**: the `fdp-*` commands and the Python
package `fdptools`. Page text: `packaging/pypi/README.md`. Decisions: D62-D64.

## Releasing

1. Set `VERSION`, update `docs/STATUS.md`, merge to `main`.
2. Optional trial: push the commit to a branch `testpypi/X.Y.Z`
   (`git push origin HEAD:testpypi/X.Y.Z`). It is uploaded to TestPyPI only.
3. Push the tag: `git tag X.Y.Z && git push origin X.Y.Z`. The workflow
   `.github/workflows/pypi.yml` builds, uploads to TestPyPI, installs from there on
   four systems, and then waits for approval of the environment `pypi`.

A version can be uploaded only once, also to TestPyPI: files of a version that is
already there are skipped, so a changed package needs a new version.

## One-time setup

Trusted Publishing, no API token. On <https://test.pypi.org/manage/account/publishing/>
and <https://pypi.org/manage/account/publishing/> add a pending publisher: project
`Fermi-Data-Platform-Tools`, owner `normanajn`, repository
`Fermi-Data-Platform-Tools`, workflow `pypi.yml`, environment `testpypi` or `pypi`.
On GitHub the environments of the same names; `pypi` with a required reviewer.

## Installing from TestPyPI

Dependencies must come from PyPI: names on TestPyPI can belong to anyone.

```sh
python3 -m venv /tmp/fdp && . /tmp/fdp/bin/activate
pip install "Fermi-Data-Platform-htgettoken>=2.7.2"
pip install --no-deps --index-url https://test.pypi.org/simple/ Fermi-Data-Platform-Tools
fdp-diag
```

## Contents

| | Linux | macOS | Windows |
|---|---|---|---|
| Wheels | manylinux_2_28, x86_64 and aarch64 | 14+, arm64 | x64 |
| libfdp | shared, in `fdptools/` | shared | static, in each program |
| OpenSSL, Boost, yaml-cpp | static (vcpkg) | static (vcpkg) | static (vcpkg) |
| libcurl | static (vcpkg) | system | static (vcpkg) |
| CA certificates | of the system, searched at run time | system | Windows store |
| XRootD | no | no | no |

The programs are in `fdptools/bin`; pip's `fdp-*` scripts start them
(`fdptools/_cli.py`). No Intel Mac wheels: current `cryptography`, which htgettoken
needs, has none either.

## Local build

```sh
packaging/pypi/build-deps.sh      # macOS: ~/fdp-vcpkg, several minutes
export MACOSX_DEPLOYMENT_TARGET=14.0 CMAKE_TOOLCHAIN_FILE=$HOME/fdp-vcpkg/scripts/buildsystems/vcpkg.cmake
export SKBUILD_CMAKE_DEFINE="FDP_WITH_XROOTD=OFF;FDP_WITH_OPENMP=OFF;VCPKG_TARGET_TRIPLET=arm64-osx-wheel"
python -m build && pip install dist/*.whl pytest h2
python packaging/pypi/test_wheel.py
```
