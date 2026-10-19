# Project status

Last updated: 2026-10-19 (version 0.9.1).  Phases follow the approved plan;
"live" means verified against the production FDP services from macOS.

| Phase | Scope | State | Notes |
|---|---|---|---|
| P0 | Repo, CMake, bootstrap (sh/ps1), venv, artifacts, CI | done | private repo normanajn/Fermi-Data-Platform-Tools; CI workflow added (Linux/macOS build+test, Windows build) |
| P1 | libfdp core: config layering, HTTP, tokens (htgettoken), diagnostics; fdp-token, fdp-diag | done | live: duneread/dunewrite tokens fetched via htgettoken, scopes checked |
| P2 | WebDAV backend; fdp-ls/get/put/rm/mkdir/stat | done | live: anonymous and authenticated ls/get/put/rm/mkdir, 1 GB download verified |
| P3 | XRootD backend (XrdCl), WebDAV TPC (fdp-tpc) | done | live XRootD read+write with ztn tokens; TPC verified on the mock only |
| P4 | MetaCat REST client, AmSC generate/validate/declare/update; fdp-meta | done | live: reads and token login; **declare not run against production** (awaiting a namespace choice) |
| P5 | Globus PKCE login, AmSC data API (fdp-globus) | done (code) | live: API /health ok, authorize URL accepted by Globus Auth; **login/submit need the user's Globus login** |
| P6 | Python bindings (fdptools, pybind11) | done | tested on Python 3.12 and 3.9 |
| P7 | Qt6 Widgets GUI fdp-qt | done | live listing + MetaCat panel verified by offscreen screenshots; QtTest suite |
| P8 | SwiftUI macOS app FDP Browser | done | live listing + inspector verified; XCTests |
| P9 | Packaging (pkg/dmg, RPM, Windows installer), dependency bundling | macOS done; Linux/Windows not started | `scripts/package-macos.sh`: self-contained FDP Browser.app (dylibs, XRootD plugins, CLIs, htgettoken helper), pkg/dmg/zip, Developer ID signing verified; notarization blocked until the Apple developer agreement is renewed; minimum macOS 26 with Homebrew-built deps |

0.9.1: token discovery (D31, D32): tokens from plain htgettoken runs (e.g.
`novaendwrite` in `/tmp/bt_u503`) are listed by `fdp-token scan`, both GUIs
and `fdp-diag`, and used for paths their scopes cover; GUIs rescan every 15 s
and can renew one or all tokens; `fdp-token refresh`.  Path tooltips in both
GUIs and `fdp-token which PATH` name the token an operation would use and why
(D33); the FDP Browser sidebar no longer shrinks below 240 pt (D34).

## Open items

1. amscana token/scopes; a production MetaCat declaration test (namespace containing "test").
2. `/amsc` currently has no `mu2e` or `nova` directories.
3. htgettoken on Windows 11 is untested; the Windows build needs CI confirmation.
4. Globus: the default client id is the public AmSC one; register an own native app if preferred.
5. P9 packaging: Linux RPM/tarball and Windows installer; macOS notarization
   (`notarytool` answers HTTP 403 "A required agreement is missing or has
   expired" until the agreement is accepted at developer.apple.com); macOS 14
   compatibility needs dependencies built for 14.
