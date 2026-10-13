# Project status

Last updated: 2026-10-13 (version 0.8.0).  Phases follow the approved plan;
"live" means verified against the production FDP services from macOS.

| Phase | Scope | State | Notes |
|---|---|---|---|
| P0 | Repo, CMake, bootstrap (sh/ps1), venv, artifacts, CI | done | private repo normanajn/Fermi-Data-Platform-Tools; CI workflow added (Linux/macOS build+test, Windows build) |
| P1 | libfdp core: config layering, HTTP, tokens (htgettoken), diagnostics; fdp-token, fdp-diag | done | live: diag reaches WebDAV, MetaCat 4.1.4, AmSC API; **interactive token fetch not yet exercised** (needs the user's browser login) |
| P2 | WebDAV backend; fdp-ls/get/put/rm/mkdir/stat | done | live: anonymous ls/stat/get with adler32 verification on /amsc and /amsc/public; **authenticated put/rm/mkdir pending a dunewrite token**; full write path verified against the mock dCache |
| P3 | XRootD backend (XrdCl), WebDAV TPC (fdp-tpc) | done (code) | FDP xrootd door rejects anonymous requests ([3010]); backend attaches a role token, **live xrootd test pending a token**; TPC verified on the mock only |
| P4 | MetaCat REST client, AmSC generate/validate/declare/update; fdp-meta | done | live: namespaces, datasets, files, find-by-path, MQL; **login/declare pending token** (verified on mock MetaCat) |
| P5 | Globus PKCE login, AmSC data API (fdp-globus) | done (code) | live: API /health ok, authorize URL accepted by Globus Auth; **login/submit need the user's Globus login** |
| P6 | Python bindings (fdptools, pybind11) | done | tested on Python 3.12 and 3.9 |
| P7 | Qt6 Widgets GUI fdp-qt | done | live listing + MetaCat panel verified by offscreen screenshots; QtTest suite |
| P8 | SwiftUI macOS app FDP Browser | done | live listing + inspector verified; XCTests |
| P9 | Packaging (pkg/dmg, RPM, Windows installer), dependency bundling | not started | Homebrew dylibs target newer macOS than 14: bundle/rebuild deps for distribution |

## Open items

1. Live authenticated tests (run once by the user, see docs/TEST_MATRIX.md "live"):
   `fdp-token get -r duneread`, `-r dunewrite`, `-r amscana`; then `pytest tests/python --live`.
2. Confirm what `amscana` grants (scope claim) and nominate a scratch area for write tests
   (e.g. `/amsc/dune/scratch/anorman`).  Note: `/amsc` currently has no `mu2e` or `nova` directories.
3. htgettoken on Windows 11 is untested; the Windows build needs CI confirmation.
4. Globus: the default client id is the public AmSC one; register an own native app if preferred.
5. P9 packaging.
