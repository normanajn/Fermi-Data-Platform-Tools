# Design decisions

| # | Decision | Alternatives considered | Reason |
|---|---|---|---|
| D1 | One C++17 core, **libfdp**, with a JSON-based **C ABI** (`fdp_c.h`) | parallel Python and C++ implementations | one implementation for CLI, Qt, Swift and Python; Swift calls C directly (same approach as ReadMD) |
| D2 | **Native C++ CLIs** (`fdp-*`), Boost.Program_options | Python CLIs | no Python runtime needed; the same binaries ship with the GUIs |
| D3 | **pybind11** bindings (`fdptools._native`) + Python facade | ctypes over the C ABI | typed objects, GIL release around network calls, same pattern as ecl-client |
| D4 | libcurl + OpenSSL; Boost.PropertyTree (XML), Boost.JSON, yaml-cpp | pugixml / nlohmann-json | user preference for Boost; yaml-cpp because Boost has no YAML |
| D5 | Tokens via the **htgettoken executable**, one file per (issuer, role): `fdp_bt_u<uid>_<issuer>_<role>` | reimplementing the vault/OIDC flow; one shared `bt_u<uid>` | htgettoken has no library API (single `main()`); per-role files stop `duneread`/`dunewrite` overwriting each other |
| D6 | **Role resolution** from a `roles:` map: `/amsc/<project>` → `<project>read/write`; `-r` overrides; public WebDAV reads anonymous | single global role | matches how FDP roles are issued (dune/mu2e/nova/amscana) and lets any role be added in YAML |
| D7 | No token on **public WebDAV reads** | always send a token | a token whose scopes do not cover /amsc/public can make dCache refuse an anonymous read |
| D8 | **XRootD always sends a token** (`authz` CGI) | anonymous reads | the FDP xrootd door answers `[3010] Authentication required` to anonymous requests (verified 2026-10-13 with xrdfs too) |
| D9 | **No overwrite by default** on put; `--replace` = DELETE+PUT, `--skip-existing` | silent overwrite | dCache refuses overwrites ("Operation not permitted"); explicit choice avoids data loss |
| D10 | **adler32** verification: Digest header on GET, `Digest:` sent with PUT and compared to PROPFIND `Checksums` afterwards; downloads land in `*.fdp-part` | no verification / sha256 | adler32 is dCache's native checksum (free on the server); partial files never look complete |
| D11 | **OpenMP** `parallel for schedule(dynamic,1)` across files | std::thread pool | user preference; serial fallback when OpenMP is absent |
| D12 | **MetaCat** native REST client; JSON text at the API boundary; own session file `~/.config/fdp/metacat_token` | wrap metacat-client (Python) | GUIs need MetaCat without Python; JSON text is consumable by Qt, Swift and Python alike; the official token library is left untouched |
| D13 | MetaCat **find-by-path**: `files where name = '<basename>'` filtered on `fn.path`, falling back to an `fn.path` query | always query `fn.path` | name lookups are indexed: 0.13 s vs 2.3 s measured on amsc_meta_prod |
| D14 | Globus defaults to the **AmSC public native client** (`57554043-…`) and resource server (`08da012c-…`) | registering our own client (plan default) | the AmSC API's scope belongs to that resource server; the documented token script uses this client; overridable in YAML |
| D15 | Qt GUI in **C++ Qt6 Widgets**, QThreadPool `Job`s emitting queued signals | PySide6 | links libfdp directly; signals keep UI updates on the GUI thread (user rule) |
| D16 | Private **Qt 6 SDK via aqtinstall** in `~/Qt` when Homebrew `qtbase` conflicts with a linked `qt@5` | `brew unlink qt@5` | does not alter the user's global Homebrew links |
| D17 | macOS app in **SwiftUI, macOS 14+**, `@Observable`, `.inspector` attached to the detail column | AppKit (as ReadMD) | less code for tables/split views; attaching the inspector to the split view caused the layout to overflow the window (seen in screenshots and fixed) |
| D18 | Config precedence **command line > FDP_* env > .env > YAML > defaults**; env name = `FDP_` + key upper-cased, `.`→`_` | ad-hoc env names | uniform, documented, testable (unit + CLI tests) |
| D19 | libfdp **shared** by default, built for **macOS 14** | static | the Swift app and Python wheel load it; deployment target matches the app |
| D20 | Data transfers have **no overall timeout**; `transfer.stall_timeout` (120 s without progress, libcurl LOW_SPEED) aborts them; `transfer.timeout` applies to metadata calls only; download retries resume the `.fdp-part` | one per-request timeout | review finding: a 600 s whole-request timeout made files larger than ~10 GB impossible to transfer |
| D21 | `Client` keeps **immutable state snapshots** (config + TokenManager + backends); `reconfigure()` installs a new one and retired ones stay alive | mutex around every operation | review finding: reconfiguring during a transfer (GUI settings, C ABI) freed objects in use; snapshots make it safe without blocking the GUI |
| D22 | A replica that fails post-upload verification is **deleted**; DELETE/MKCOL retries treat 404/405 on a retry as success; HTTP 409 maps to "parent directory missing" (not "exists"); per-item `code` drives exit statuses | leave the replica; message matching | review findings 3, 6, 10 |
