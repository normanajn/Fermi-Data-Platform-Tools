# Installing, building and running Fermi Data Platform Tools

This guide covers macOS, Linux and Windows 11: system dependencies, the Python
virtual environment, the CMake build (libfdp, the `fdp-*` CLIs, the `fdptools`
Python extension, the `fdp-qt` GUI), the macOS app *FDP Browser*, and the
tests. All commands are run from the repository root unless noted.

## 1. Quick start

```sh
git clone git@github.com:normanajn/Fermi-Data-Platform-Tools.git
cd Fermi-Data-Platform-Tools
./bootstrap.sh --install-deps      # system packages, venv/, build/, ctest
build/fdp-diag                     # endpoints, htgettoken, tokens
build/fdp-ls -l /amsc/public
```

`bootstrap.sh --help` lists every option; see also `man -M man bootstrap`.

## 2. macOS (13+ for the CLIs, 14+ for FDP Browser)

Dependencies come from Homebrew:

```sh
brew install cmake boost yaml-cpp openssl@3 cppunit pkg-config libomp pybind11 xrootd xcodegen
./bootstrap.sh                     # or ./bootstrap.sh --install-deps to let it run brew
```

libcurl comes from the macOS SDK. OpenMP uses Homebrew's `libomp`, which
CMake finds automatically under `/opt/homebrew/opt/libomp`.

### Qt 6 for fdp-qt

Homebrew's `qtbase` refuses to install while `qt@5` is linked (both provide
`qmake` and friends). To avoid unlinking `qt@5`, install a private Qt 6 into
`~/Qt` with aqtinstall. This touches no system packages:

```sh
./bootstrap.sh --aqt-qt 6.11.3                       # downloads ~/Qt/6.11.3/macos, builds with Qt
./bootstrap.sh --qt-prefix ~/Qt/6.11.3/macos         # reuse an existing Qt
brew install qtbase && ./bootstrap.sh --with-qt      # if qt@5 is not linked
```

`--with-qt` without a prefix uses Homebrew `qtbase` if present, else the newest
`~/Qt/6.*/macos`.

### Deployment target

`CMAKE_OSX_DEPLOYMENT_TARGET` defaults to 14.0, matching FDP Browser. Homebrew
bottles are built for newer macOS releases, so the linker warns
(`built for newer version`). Builds work on the build machine. Redistributable
binaries need dependencies built for 14.0 (packaging phase).

## 3. Linux (RHEL/Alma 9, Fedora, Debian/Ubuntu)

```sh
./bootstrap.sh --install-deps            # uses sudo dnf / sudo apt-get
```

Packages it installs:

| dnf | apt |
|-----|-----|
| gcc-c++ cmake make libcurl-devel openssl-devel boost-devel yaml-cpp-devel cppunit-devel pkgconf-pkg-config python3-devel pybind11-devel xrootd-client-devel (qt6-qtbase-devel with --with-qt) | g++ cmake make libcurl4-openssl-dev libssl-dev libboost-all-dev libyaml-cpp-dev libcppunit-dev pkg-config python3-dev python3-venv pybind11-dev libxrootd-client-dev (qt6-base-dev with --with-qt) |

On EL9, `xrootd-client-devel` comes from EPEL or OSG; if it is missing, build
with `--no-xrootd`. Boost must be at least 1.75 (Boost.JSON); on older
distributions install a newer Boost and pass
`CMAKE_ARGS="-DBoost_ROOT=/opt/boost"`.

The Python code (fdptools, tests) supports Python 3.9, the EL9 system Python:

```sh
PYTHON=/usr/bin/python3.9 ./bootstrap.sh --fresh
```

A Qt 6 without system packages: `./bootstrap.sh --aqt-qt 6.11.3` (installs
`~/Qt/6.11.3/gcc_64`).

## 4. Windows 11

Dependencies come from vcpkg; XRootD is disabled. Run from a "Developer
PowerShell for VS 2022":

```powershell
powershell -ExecutionPolicy Bypass -File bootstrap.ps1 -InstallDeps          # clones C:\vcpkg if needed
powershell -ExecutionPolicy Bypass -File bootstrap.ps1 -InstallDeps -WithQt  # adds qtbase
build\RelWithDebInfo\fdp-ls.exe -l /amsc/public
```

Parameters: `-InstallDeps -WithQt -Debug -NoBuild -NoTests -BuildDir DIR
-Vcpkg DIR -HtgettokenSrc DIR`.

htgettoken is pure Python and is installed into `venv\`, but it has not been
tested on Windows. If it does not work, obtain a token elsewhere and point the
tools at it:

```powershell
$env:BEARER_TOKEN_FILE = "C:\Users\me\bt_amsc_dunewrite"
build\RelWithDebInfo\fdp-put.exe file.h5 /amsc/dune/scratch/
```

## 5. CMake options

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
      -DFDP_BUILD_QT=ON -DCMAKE_PREFIX_PATH=$HOME/Qt/6.11.3/macos
cmake --build build -j 8
cmake --install build --prefix $HOME/.local
```

| option | default | meaning |
|--------|---------|---------|
| `FDP_SHARED` | ON | libfdp as a shared library (needed by FDP Browser and the wheel) |
| `FDP_BUILD_CLI` | ON | the `fdp-*` command-line tools |
| `FDP_BUILD_PYTHON` | OFF (ON in bootstrap and the wheel) | the `fdptools._native` pybind11 module, assembled in `build/python/fdptools` |
| `FDP_BUILD_TESTS` | ON | CppUnit, C ABI, pytest and Qt tests (ctest) |
| `FDP_BUILD_QT` | OFF | the `fdp-qt` GUI (Qt 6 Widgets) |
| `FDP_WITH_XROOTD` | ON (OFF on Windows) | XrdCl backend for root:// (skipped with a warning if not found) |
| `FDP_WITH_OPENMP` | ON | parallel file transfers (serial without OpenMP) |
| `CMAKE_OSX_DEPLOYMENT_TARGET` | 14.0 | minimum macOS |

Installation puts the CLIs in `bin/`, libfdp and its CMake package in `lib/`
(`find_package(fdp)` → `FDP::fdp`), headers in `include/fdp/`, man pages in
`share/man`, `config/fdp.yaml` in `share/fdp/`, and the shell completion
scripts in `share/zsh/site-functions/_fdp` and
`share/bash-completion/completions/fdp-*`.

### Shell completion

Options, subcommands, local files and remote FDP paths complete on TAB
(`fdp-completion(7)`).  With `--prefix $HOME/.local`:

```sh
# zsh (~/.zshrc, before compinit; /usr/local/share/zsh/site-functions is already on $fpath)
fpath=(~/.local/share/zsh/site-functions $fpath)
autoload -Uz compinit && compinit
# bash: automatic with bash-completion 2.x; otherwise in ~/.bashrc
source ~/.local/share/bash-completion/completions/fdp-ls
```

Remote completion never logs in: protected directories complete once a token
for the role is cached (`fdp-token get --role duneread`).  After an upgrade,
`rm ~/.zcompdump*` if zsh does not pick up new tools.  Every install
location, frameworks such as oh-my-zsh, bash with and without
bash-completion, and troubleshooting: [COMPLETION.md](COMPLETION.md).

## 6. Python package

Wheel build (scikit-build-core compiles libfdp and the extension and ships
libfdp next to it):

```sh
venv/bin/pip install .
venv/bin/python -c 'import fdptools; print(fdptools.__version__)'
```

Development import from a CMake build with `FDP_BUILD_PYTHON=ON`:

```sh
PYTHONPATH=build/python venv/bin/python -c 'import fdptools; print(fdptools.FDP().ls("/amsc/public")[:3])'
```

## 7. FDP Browser (macOS app)

```sh
./start-fdp-browser.sh                        # builds libfdp, generates the project, builds and opens the app
```

Manual build:

```sh
cmake --build build --target fdp
cd src/swift
xcodegen generate
xcodebuild -project FDPBrowser.xcodeproj -scheme FDPBrowser -configuration Release \
           -derivedDataPath ../../build/xcode FDP_BUILD_DIR=$PWD/../../build build
open "../../build/xcode/Build/Products/Release/FDP Browser.app" --args --path /amsc/public
```

Stop it with `./stop-fdp-browser.sh`.

In Xcode: configure the CMake tree once (`./bootstrap.sh` or `cmake -S . -B build`),
then `open src/swift/FDPBrowser.xcodeproj`, scheme **FDPBrowser**, ⌘R / ⌘U.  The
pre-build phase *Build libfdp (CMake)* runs `cmake --build $FDP_BUILD_DIR --target fdp`
(default `build/`) in a clean environment before every build, so C++ changes are
picked up (about 1 s when nothing changed).  `FDP_SKIP_CMAKE=YES` (build setting
or `xcodebuild ... FDP_SKIP_CMAKE=YES`) skips it.  The project is generated from
`src/swift/project.yml`: make changes there and rerun `xcodegen generate`, as
settings edited in the Xcode GUI are overwritten.

### macOS packages (installer, disk image, zip)

The build above links Homebrew libraries in place and runs only on the build
machine.  `scripts/package-macos.sh` (man `package-macos(1)`) makes a
self-contained bundle and packages it:

```sh
scripts/package-macos.sh --build              # ad-hoc signed, for this Mac / testing
ls dist/   # FDP-Browser-0.9.0-macos-arm64.{pkg,dmg,zip}, SHA256SUMS
```

What goes into `FDP Browser.app`:

| Path | Content |
|---|---|
| `Contents/MacOS/FDP Browser` | the SwiftUI app |
| `Contents/Helpers/fdp-*` | the eleven CLIs |
| `Contents/Helpers/htgettoken` | PyInstaller one-file htgettoken (from `venv/`); used when none is on `PATH` |
| `Contents/Frameworks/` | libfdp, OpenSSL, Boost, yaml-cpp, XrdCl, libomp and the XRootD security plugins (`libXrdSec-6.so`, `libXrdSecztn-6.so`, …), rewritten to `@rpath` by `scripts/bundle-dylibs.py` |

The installer package has two choices: the application (`/Applications`) and
the command-line tools (`/usr/local/bin/fdp-*` symlinks into the app,
`fdp-uninstall`, man pages, `/usr/local/share/fdp/fdp.yaml`):

```sh
sudo installer -pkg dist/FDP-Browser-0.9.0-macos-arm64.pkg -target /    # or double-click it
fdp-diag                                      # htgettoken: /Applications/FDP Browser.app/Contents/Helpers/htgettoken
sudo fdp-uninstall                            # removes app, links, man pages, receipts (--purge: also ~/.config/fdp)
```

The disk image is the drag-to-Applications alternative (app only).

**Minimum macOS.**  The bundle needs the highest minimum macOS of the
libraries in it.  Homebrew bottles are built for the host OS, so a package
built on macOS 26 with Homebrew requires macOS 26 (the script sets
`LSMinimumSystemVersion` and the installer's OS check accordingly) and runs
on the architecture of the build (arm64).  For older systems build the
dependencies with `MACOSX_DEPLOYMENT_TARGET=14.0` (e.g. vcpkg or source
builds) and point CMake at them.

**Signing and notarization.**  For distribution to other Macs use the
Developer ID identities and a notarytool profile:

```sh
xcrun notarytool store-credentials fdp-notary --apple-id anorman@fnal.gov --team-id H7PRZ8RA2Z   # once
FDP_SIGN_IDENTITY="Developer ID Application: Andrew Norman (H7PRZ8RA2Z)" \
FDP_INSTALLER_IDENTITY="Developer ID Installer: Andrew Norman (H7PRZ8RA2Z)" \
FDP_NOTARY_PROFILE=fdp-notary scripts/package-macos.sh --build
spctl --assess --type install -v dist/FDP-Browser-0.9.0-macos-arm64.pkg   # accepted, source=Notarized Developer ID
```

Every Mach-O file is signed with the hardened runtime and a timestamp; the
htgettoken helper additionally gets `disable-library-validation`
(`packaging/macos/htgettoken.entitlements`) because PyInstaller's bootloader
loads the Python runtime it unpacks.  An ad-hoc build opened on another Mac
is blocked by Gatekeeper; allow it in System Settings > Privacy & Security >
"Open Anyway", or `xattr -dr com.apple.quarantine "/Applications/FDP Browser.app"`.

## 8. Running the GUIs

```sh
./start-fdp-qt.sh --remote /amsc/dune --local ~/data
./stop-fdp-qt.sh --clean ~/data
```

## 9. Tests

```sh
ctest --test-dir build --output-on-failure                     # CppUnit, C ABI, pytest (mock servers), Qt
venv/bin/python -m pytest tests/python --bindir build          # CLI + Python API against mock dCache/MetaCat
venv/bin/python -m pytest tests/python --bindir build --live   # also tests marked live (real FDP)
QT_QPA_PLATFORM=offscreen build/src/cpp/qt/fdp-qt-tests -platform offscreen
cd src/swift && xcodebuild -project FDPBrowser.xcodeproj -scheme FDPBrowser \
    -derivedDataPath ../../build/xcode FDP_BUILD_DIR=$PWD/../../build test
```

The mock servers live in `tests/python/mock_dcache.py`, which can also run
standalone: `python3 tests/python/mock_dcache.py --port 8080 --root /tmp/mockroot`.

## 10. First-run checklist

1. **htgettoken.** Bootstrap installs it into `venv/`. Either activate the
   venv (`source venv/bin/activate`) or set the path explicitly:

   ```sh
   venv/bin/pip install htgettoken                  # or: venv/bin/pip install ../htgettoken
   mkdir -p ~/.config/fdp
   printf 'token:\n  htgettoken: %s\n' "$PWD/venv/bin/htgettoken" > ~/.config/fdp/fdp.yaml
   ```

   (`FDP_TOKEN_HTGETTOKEN=/path/to/htgettoken` does the same for one shell.)
   Note that `./config/fdp.yaml` takes precedence over `~/.config/fdp/fdp.yaml`
   when you run from the repository root.
2. **Diagnostics:** `build/fdp-diag /amsc/dune`. Endpoints should be `ok`;
   tokens show `skip` until fetched.
3. **Tokens** (a browser login the first time per role):

   ```sh
   build/fdp-token get --role duneread
   build/fdp-token get --role dunewrite
   build/fdp-token list
   ```
4. **MetaCat session** for declaring: `build/fdp-meta login`.
5. **Globus** (only for `fdp-globus`): `build/fdp-globus login -C fdp_public -C nersc --domain nersc.gov`.
