# Windows test record: Windows 11 Home 26200

Platform test of fdp-tools 0.10.0 with the **MSVC + vcpkg toolchain** (the
`bootstrap.ps1` path).  Status: **builds clean and all automated checks pass**
(2026-10-22), after the three fixes recorded below.  Before them the build did
not reach a compiler on a fresh machine, and `bootstrap.ps1` reported success
anyway — which is why CI had not caught it.

No live authenticated check was run: this is an off-site machine with no
Fermilab credential, and the dCache WebDAV door refuses TLS from here (see
*Live checks* below).

## Host

| Item | Value |
|---|---|
| OS | Windows 11 Home 10.0.26200 x64 |
| Toolchain | MSVC 14.44.35207 (VS 2022 BuildTools 17.14.42), CMake 4.4.4, Windows SDK 10.0.26100 |
| Python | 3.13.12 (python.org installer; venv at `venv\`) |
| vcpkg | 2026-09-26, triplet `x64-windows`, at `C:\vcpkg` |
| Deps | openssl 3.6.5, curl, boost 1.92, yaml-cpp 0.9.0, cppunit; pybind11 3.1.0 from pip |
| XRootD | off (the `WIN32` default in `CMakeLists.txt`) |
| Qt | not built (`-WithQt` builds `qtbase` from source; not attempted) |

A fresh machine needs roughly 4 GB of toolchain before the project will
configure.  `winget install Kitware.CMake` and
`winget install Microsoft.VisualStudio.2022.BuildTools --override "--quiet
--wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"`
cover it; the vcpkg dependency build then takes about 19 minutes.

## Fixes this platform required

| # | Symptom | Cause | Fix |
|---|---|---|---|
| 1 | `http.cpp(225): error C2589: '(': illegal token on right side of '::'` | `windows.h`, reached through `curl.h`, defines `min`/`max` as macros. `util.cpp` already defined `NOMINMAX` locally, so one file had been patched and eight others were still exposed. | `add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)` in the top-level `if(WIN32)` block, so it covers every target |
| 2 | `Could NOT find Python3 (missing: Development.Module)` against a working 3.13 interpreter | the vcpkg `pybind11` port pulls in vcpkg's own `python3` (3.14), whose `vcpkg-cmake-wrapper.cmake` pins `Python3_INCLUDE_DIR`/`LIBRARY` into the vcpkg tree with `NO_DEFAULT_PATH` | drop `pybind11` from the vcpkg package list in `bootstrap.ps1`; it was already unused, since `-Dpybind11_DIR` points at pip's copy |
| 3 | configure and build failed, script printed `Done.` and returned 0 | `$ErrorActionPreference` does not apply to native command exit codes, and the last statement was an unconditional `Write-Host` | `Invoke-Checked` wrapper around each `git`, `vcpkg`, `cmake` and `ctest` call |

Fix 3 is the one that matters for CI: the `windows-2022` job runs
`bootstrap.ps1` as its only step, so the job could not go red.

## Test-only corrections

| Test | Symptom | Cause |
|---|---|---|
| `test_cli_mock::test_stat`, `test_meta_mock::test_generate_remote`, `test_python_api::test_ls_stat_read` | size 13 not 12, adler32 `22e90474` not `1e720467` | `conftest.py` built its fixture with `Path.write_text("hello world\n")`; text mode writes CRLF on Windows.  Now `write_bytes`. |
| `fdp-c-api-tests` | passed, but took 600 s — the whole runtime of `ctest` | the test points at `http://127.0.0.1:9` expecting connection-refused, but Windows' Simple TCP/IP Services (`TCPSVCS.exe`) listens on the discard port, accepts, and swallows the request, so libcurl waited out `transfer.timeout: 600`.  The test now caps its own timeouts. |
| `test_meta_mock::test_declare_flow` | `0o666 != 0o600` on the MetaCat token | Windows reports `0666` for every file whatever the ACL says.  The mode assertion is now POSIX-only; the file-exists assertion runs everywhere. |
| `fdp-cli-mock-tests` (whole suite) | `ImportError: cannot import name '_native'` aborted collection | Visual Studio is a multi-config generator and appended `/$<CONFIG>` to `LIBRARY_OUTPUT_DIRECTORY`, putting the extension one directory below its `__init__.py`.  Fixed with `$<1:...>`. |

`__init__.py` already handled the harder half of this correctly: it calls
`os.add_dll_directory()` and honours `$FDP_DLL_DIR`, which is what Windows
needs to find `fdp.dll` beside the extension.

## Automated results (2026-10-22)

`powershell -ExecutionPolicy Bypass -File bootstrap.ps1 -Vcpkg C:\vcpkg`
: configure, build and test, exit 0.

| Suite | Result |
|---|---|
| build | 0 errors; 7 `C4996` warnings.  `C4251`/`C4275` (673 of them) suppressed in the `if(MSVC)` block, since every exported class holding a `std::` member triggers one and the noise would bury a real warning |
| `fdp-c-api-tests` | pass, 5.06 s (600 s before the timeout fix) |
| `fdp-cli-mock-tests` | pass, 26.52 s |
| `fdp-unit-tests` | pass, 0.05 s |
| `ctest` total | 3/3, 100% |
| `pytest tests/python` | 37 passed, 8 skipped, 0 failed |

Artifacts in `build\RelWithDebInfo\`: all 11 `fdp-*.exe` tools, `fdp.dll`,
`_native.cp313-win_amd64.pyd`, and the vcpkg runtime DLLs staged beside them.
`fdp-ls --version` reports `fdp-ls 0.10.0`.

Python bindings verified by hand:
`import fdptools; Config().get("endpoints.webdav")` returns
`https://amsc.fnal.gov:2880`.

## Live checks

`fdp-diag` from the Windows build, off-site, with no credential:

| Check | Result |
|---|---|
| config | ok — `libfdp 0.10.0`, `xrootd support: no` |
| metacat | ok — `metacat.fnal.gov:9443` server version 4.1.4 |
| amsc-data-api | ok — `{"status":"ok"}` |
| webdav | **FAIL** — `PROPFIND https://amsc.fnal.gov:2880/amsc/public: SSL connect error` |
| htgettoken | FAIL — not on `PATH` unless the venv is activated |
| xrootd, clock, role tokens | skipped (not built / no server Date header / none cached) |

The WebDAV failure is **not** a Windows or libfdp defect.  TCP connects to
2880 and the TLS handshake is then cut off; three independent TLS stacks on
this machine (Windows schannel, .NET `SslStream`, Python/OpenSSL) fail
identically, while `metacat.fnal.gov:9443` negotiates TLS 1.2 from the same
box.  Most likely an access policy on the 2880 door for off-site clients.
Needs a same-network Linux comparison to confirm.

**Consequence:** no WebDAV transfer, not even an anonymous public read, was
exercised against production on Windows.  Treat that as untested, not working.

## Still untested on Windows

| Check | Needs |
|---|---|
| Any authenticated operation | a Fermilab credential, and `htgettoken` working on Windows (it has its own blocker; see that repo) |
| Anonymous and authenticated WebDAV against production | a network from which the 2880 door completes a TLS handshake |
| XRootD backend | an XRootD client build for Windows; `FDP_WITH_XROOTD` defaults off under `WIN32` |
| fdp-qt | `bootstrap.ps1 -WithQt`, which builds `qtbase` from source through vcpkg |
| Third-party copy, Globus | a credential and the endpoints above |
