# Installing, building and running Fermi Data Platform Tools

This guide covers macOS, Linux and Windows 11: system dependencies, the Python
virtual environment, the CMake build (libfdp, the `fdp-*` CLIs, the `fdptools`
Python extension) and the tests. All commands are run from the repository root unless noted.

## 1. Quick start

```sh
git clone git@github.com:normanajn/Fermi-Data-Platform-Tools.git
cd Fermi-Data-Platform-Tools
./bootstrap.sh --install-deps      # system packages, venv/, build/, ctest
build/fdp-diag                     # endpoints, htgettoken, tokens
build/fdp-ls -l /amsc/public
```

`bootstrap.sh --help` lists every option; see also `man -M man bootstrap`.

## 2. macOS (14+)

Dependencies come from Homebrew:

```sh
brew install cmake boost yaml-cpp openssl@3 cppunit pkg-config libomp pybind11 xrootd
./bootstrap.sh                     # or ./bootstrap.sh --install-deps to let it run brew
```

libcurl comes from the macOS SDK. OpenMP uses Homebrew's `libomp`, which
CMake finds automatically under `/opt/homebrew/opt/libomp`.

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
| gcc-c++ cmake make libcurl-devel openssl-devel boost-devel yaml-cpp-devel cppunit-devel pkgconf-pkg-config python3-devel pybind11-devel xrootd-client-devel | g++ cmake make libcurl4-openssl-dev libssl-dev libboost-all-dev libyaml-cpp-dev libcppunit-dev pkg-config python3-dev python3-venv pybind11-dev libxrootd-client-dev |

On EL9, `xrootd-client-devel` comes from EPEL or OSG; if it is missing, build
with `--no-xrootd`. Boost must be at least 1.75 (Boost.JSON); on older
distributions install a newer Boost and pass
`CMAKE_ARGS="-DBoost_ROOT=/opt/boost"`.

The Python code (fdptools, tests) supports Python 3.9, the EL9 system Python:

```sh
PYTHON=/usr/bin/python3.9 ./bootstrap.sh --fresh
```

## 4. Windows 11

Windows is supported **through WSL2** (D65): `wsl --install -d Ubuntu`, then follow
section 3, or `pip install Fermi-Data-Platform-Tools`, inside WSL.

The native build below works and its tests pass, but access to the production FDP
from native Windows is unconfirmed and not supported.

Dependencies come from vcpkg; XRootD is disabled. Run from a "Developer
PowerShell for VS 2022":

```powershell
powershell -ExecutionPolicy Bypass -File bootstrap.ps1 -InstallDeps          # clones C:\vcpkg if needed
build\RelWithDebInfo\fdp-ls.exe -l /amsc/public
```

Parameters: `-InstallDeps -Debug -NoBuild -NoTests -BuildDir DIR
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
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 8
cmake --install build --prefix $HOME/.local
```

| option | default | meaning |
|--------|---------|---------|
| `FDP_SHARED` | ON | libfdp as a shared library (needed by the GUIs and the wheel) |
| `FDP_BUILD_CLI` | ON | the `fdp-*` command-line tools |
| `FDP_BUILD_PYTHON` | OFF (ON in bootstrap and the wheel) | the `fdptools._native` pybind11 module, assembled in `build/python/fdptools` |
| `FDP_BUILD_TESTS` | ON | CppUnit, C ABI and pytest tests (ctest) |
| `FDP_WITH_XROOTD` | ON (OFF on Windows) | XrdCl backend for root:// (skipped with a warning if not found) |
| `FDP_WITH_OPENMP` | ON | parallel file transfers with OpenMP (std::thread without it) |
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

From PyPI, with the `fdp-*` commands: `pip install Fermi-Data-Platform-Tools`
(prerequisites on Linux: `packaging/pypi/README.md`; releases: [PYPI.md](PYPI.md)).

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

## 7. GUIs and macOS packages

`fdp-qt`, FDP Browser and the macOS installer packages (pkg/dmg/zip, which also
carry the `fdp-*` tools) are built from [Fermi-Data-Platform-GUI](https://github.com/normanajn/Fermi-Data-Platform-GUI).

## 8. Tests

```sh
ctest --test-dir build --output-on-failure                     # CppUnit, C ABI, pytest (mock servers)
venv/bin/python -m pytest tests/python --bindir build          # CLI + Python API against mock dCache/MetaCat
venv/bin/python -m pytest tests/python --bindir build --live   # also tests marked live (real FDP)
```

The mock servers live in `tests/python/mock_dcache.py`, which can also run
standalone: `python3 tests/python/mock_dcache.py --port 8080 --root /tmp/mockroot`.

## 9. First-run checklist

1. **htgettoken.** Bootstrap installs it into `venv/`. Either activate the
   venv (`source venv/bin/activate`) or set the path explicitly:

   ```sh
   venv/bin/pip install Fermi-Data-Platform-htgettoken   # or: venv/bin/pip install ../htgettoken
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
