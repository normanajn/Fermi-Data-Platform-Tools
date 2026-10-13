# Test and compatibility matrix

## Automated suites (2026-10-13, macOS 26.6 arm64, AppleClang 17, Xcode 26.6)

| Suite | Runner | Count | Result | Covers |
|---|---|---|---|---|
| libfdp unit | CppUnit (`ctest`: fdp-unit-tests) | 29 tests | pass | config layering/env/.env/YAML round trip, JWT decode, WLCG scope matching, role resolution (incl. xrootd non-anonymous), token files, locations/URLs/percent-encoding, PROPFIND parsing of captured dCache responses, adler32/sha256/Digest, Globus scope/URL/PKCE, TPC perf markers |
| C ABI | C program (`ctest`: fdp-c-api-tests) | 1 (13 checks) | pass | config get/set, error codes and messages, role_for, metacat validate, network error mapping |
| CLI end-to-end | pytest + mock dCache/MetaCat (`ctest`: fdp-cli-mock-tests) | 24 | pass | ls/-l/--json/-R, private needs token, public reads send no token, stat, get + verify + rename, existing local, resume, put through redirect with Expect: 100-continue, no-overwrite/--skip-existing/--replace, recursive parallel put/get, retry after 503, dry run, mkdir -p, rm prompt/-r/-n, token list/show/path/--for, cached role token, config precedence, usage errors, TPC pull; regressions: corrupt upload removed, transfer longer than timeout, duplicate destinations, missing parent → 5 |
| fdp-meta end-to-end | pytest + mock MetaCat | 7 | pass | generate local/remote, nsubdirs + duplicates, bad-name policies, validate rules, login (mode 600), declare creating namespace/dataset, files/find/query, 409 on re-declare, update, logout, dry run |
| Python API | pytest (fdptools) | 9 | pass | config, ls/stat/read_bytes, get/put with progress, cancel from callback, GIL released, MetaCat round trip, diagnostics; regressions: diagnostics leave token fetching on, reconfigure during 4 concurrent puts |
| Qt GUI | QtTest offscreen (`ctest`: fdp-qt-tests) | 5 | pass | Job signal delivery in GUI thread, failure codes, cancel, JsonTree, TransferModel |
| Swift app | XCTest (`xcodebuild test`) | 7 | pass | C ABI wrapper config/roles/errors/MetaCat validate, JSON decoding, JSON outline |

A correctness review (14 findings, docs/DECISIONS.md D20-D22) was fixed with regression tests above.

## Platform / toolchain matrix

| Platform | Compiler | Python | XRootD | Qt | Build | Tests | Notes |
|---|---|---|---|---|---|---|---|
| macOS 26.6 arm64 | AppleClang 17 | 3.12.1 | 6.2.0 | 6.11.3 (aqt) | pass | all suites pass | development machine |
| macOS 26.6 arm64 | AppleClang 17 | 3.9.6 (system) | 6.2.0 | - | pass (bindings) | 40 pytest pass | Python 3.9 compatibility check |
| macOS 14 (deployment target) | - | - | - | - | builds for 14.0 | - | Homebrew dylibs target 15/26: rebuild deps for distribution (P9) |
| Linux (AlmaLinux 9 / Ubuntu 24.04) | GCC | 3.9 / 3.12 | distro | qt6-base | CI | CI | `.github/workflows/ci.yml`; not yet run |
| Windows 11 | MSVC 2022 + vcpkg | 3.12 | off | qtbase | CI | CI | htgettoken on Windows untested |

## Live checks against production (anonymous)

| Check | Protocol | Result |
|---|---|---|
| `fdp-ls -l /amsc`, `/amsc/public/treasure/aoj/data` | WebDAV | pass |
| `fdp-stat` (adler32 be111976 for RunG_batch0.h5) | WebDAV | pass |
| `fdp-get /amsc/amsc.txt` with adler32 verification; exists → exit 6; --skip-existing | WebDAV | pass |
| `fdp-get -rn /amsc/public/treasure` (plan) | WebDAV | pass |
| `fdp-stat --protocol xrootd` public | XRootD | fails with [3010] Authentication required (server policy; same with xrdfs) |
| `fdp-meta version/namespaces/datasets/files/find/query` | MetaCat | pass |
| `fdp-globus health`, authorize URL | AmSC API / Globus | pass (login itself not exercised) |
| fdp-qt and FDP Browser listing + metadata (screenshots in docs/images) | WebDAV + MetaCat | pass |

## Live authenticated checks (2026-10-13, roles duneread + dunewrite)

| Check | Result |
|---|---|
| `fdp-token get -r duneread` / `-r dunewrite` without a browser (existing vault token) | pass; scopes `storage.read:/amsc/dune/`, `storage.read:/amsc/neutrino/dune`; dunewrite adds `storage.modify:/amsc/dune`, `storage.create/modify:/amsc/neutrino/dune` |
| `fdp-diag /amsc/dune/x`: token scopes cover the path | pass |
| `fdp-ls /amsc/dune` (WebDAV and XRootD) | pass |
| 1 GB download `dune_1gbtestfile.20260507.1`, adler32 93b40001 verified | WebDAV 164 s (6.2 MB/s), XRootD 117 s (8.7 MB/s), files identical |
| `pytest tests/python/test_live.py --live` with `FDP_LIVE_SCRATCH=/amsc/dune` | **7/7 pass**: WebDAV and XRootD mkdir/put (adler32)/no-overwrite (exit 6)/replace/get round trip/rm -r; temp dirs removed |
| XRootD public path with a dune token | refused by dCache (token restrictions), reported with a hint (exit 4) |
| `fdp-meta login` / `whoami` (issuer default role) | pass |

## Live checks still pending

| Check | Needs |
|---|---|
| amscana token and its scopes | `fdp-token get -r amscana` |
| `fdp-meta declare` into a namespace containing "test" | user decision (writes to the production catalog) |
| `fdp-tpc` fndcadoor → amsc | dune issuer + dunewrite |
| `fdp-globus login -C fdp_public -C nersc --domain nersc.gov`; submit/status | Globus + NERSC account |
