# Project status

Last updated: 2026-12-17 (version 0.20.2: FDP storage root CA; 0.20.1: PyPI package; 0.20.0: second security review, issues #10-#24; 0.19.0: GUIs moved to their own repository; 0.18.1: new application icon (FDP-v2) for FDP Browser and fdp-qt; 0.18.0: FDP Browser context menus and per-window state, merged per-project token issuers (0.16.0 branch); 0.17.2: GUI Renew gets full-lifetime tokens; 0.17.1: XRootD relative local paths; 0.17.0: fdp-tree, fdp-cp).  Phases follow the approved plan;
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
| P7 | Qt6 Widgets GUI fdp-qt | done (GUI repository) | live listing + MetaCat panel verified by offscreen screenshots; QtTest suite |
| P8 | SwiftUI macOS app FDP Browser | done (GUI repository) | live listing + inspector verified; XCTests |
| P9 | Packaging (pkg/dmg, RPM, Windows installer), dependency bundling | macOS done; Linux/Windows not started | `scripts/package-macos.sh`: self-contained FDP Browser.app (dylibs, XRootD plugins, CLIs, htgettoken helper), pkg/dmg/zip, Developer ID signing verified; notarized (0.10.0, 2026-10-21: pkg/dmg/zip accepted by Gatekeeper as Notarized Developer ID); minimum macOS 26 with Homebrew-built deps |

0.20.2: access to the FDP storage from systems without the emSign root CA, such as
Ubuntu and WSL2 (D66).  Examples use the existing file `/amsc/amsc.txt`.

0.20.1: PyPI package Fermi-Data-Platform-Tools (D62-D64, `docs/PYPI.md`), BSD
license.  Parallel transfers without OpenMP (std::thread); libfdp finds the
system's CA certificates when its libcurl was built elsewhere; `fdptools` finds
htgettoken in a virtual environment that is not activated.  bootstrap installs
Fermi-Data-Platform-htgettoken instead of the upstream htgettoken.

0.20.0: the open issues of the second code review (#10-#12, #14-#16, #18-#24)
fixed, each with a regression test (D57-D61).  Visible changes: `root://`
servers other than `endpoints.xrootd` are refused; one new `fdp-meta login` is
needed; downloads do not follow directory links inside the destination; two
uploads to the same destination are refused; role names are restricted to
letters, digits and `_ - . + @`.  Library ABI change: `TransferOptions` gains
`local_root` and `part_suffix`, `MetaCatSession` gains `service`.

0.19.0: `fdp-qt`, FDP Browser, the application icon and the macOS packaging moved
to [Fermi-Data-Platform-GUI](https://github.com/normanajn/Fermi-Data-Platform-GUI)
(D56).  No change to libfdp, the CLIs or fdptools.  `bootstrap.sh --with-qt`,
`--qt-prefix` and `--aqt-qt` now exit 2 with a pointer to that repository.
P7, P8 and the macOS part of P9 are tracked there.

0.18.1: new application icon, master `data/icon/fdp-v2.icns`, used by FDP
Browser (AppIcon.appiconset extracted from it) and now also by fdp-qt (bundle
`.icns` on macOS, `.ico` resource on Windows, `setWindowIcon` from Qt
resources on all platforms; fdp-qt had no icon before) (D55).

0.18.0: FDP Browser context menus: **Delete...** for files and directories
(confirmed, as the toolbar Delete), **Clear token** and **Renew all tokens**
for token rows (D52).  Each window and tab keeps its own directory,
selection and history (D53, branch feature/browser-window-state).  The
app's About version comes from `VERSION` (it showed 0.15.0; D54).  Also
merged: the per-project token issuers developed as 0.16.0 (D47, below).

0.17.2: *Renew* in fdp-qt and FDP Browser, `fdp-token get --force`,
`fdp-token refresh` and `FDP.token(force=True)` now get a newly issued token
with the full lifetime instead of vault's cached one (D51).

0.17.1: XRootD transfers with relative local paths failed in XrdCl::CopyProcess
("Invalid arguments"); local paths are now made absolute (D50).  Found while
deploying 0.17.0 to AlmaLinux 9.8 (mu2e-mgr-01, shared account mu2eshift):
build, ctest, Kerberos tokens for nova/mu2e/dune, WebDAV and XRootD
read/write round trips in /amsc/nova and /amsc/mu2e, live pytest, fdp-qt all
pass there.

0.17.0: `fdp-tree` (recursive tree view of the fdp-cd directory or given
paths; `-L`, `-d`, `-a`, `-s/-H`, `--du`, `-D`, `-f`, `--dirsfirst`,
`--charset`, nested `--json`) on the new library call `Client::walk`
(level-parallel, depth-limited, per-directory errors; C ABI `fdp_walk`,
Python `FDP.walk`), and `fdp-cp` (upload with cp(1) rules, DEST required;
shares `upload_main` with fdp-put) (D48, D49).  Man pages, completion, USAGE,
website updated; mock and live read tests pass on macOS.  New roles verified
2026-11-19: novaread/novawrite/mu2eread/mu2ewrite issued by vault (Kerberos),
scopes as expected, read access to /amsc/nova and /amsc/mu2e over WebDAV and
XRootD.  Pending: live `fdp-cp`/write test with novawrite/mu2ewrite; Linux
and Windows runs of 0.17.0.

0.16.0: per-project token issuers (D47): `roles.<project>.issuer`
(`FDP_ROLES_<P>_ISSUER`, default `token.issuer`), so the FDP roles
`amsc:novaread/novawrite/mu2eread/mu2ewrite` stay distinct from the same role
names of the experiments' own issuers.  Roles are written `ISSUER:ROLE` in
`--role`, the C ABI, Python and both GUIs; fdp-qt's token selector lists
`ISSUER:ROLE` with per-entry tooltips and its Settings roles table has an
Issuer column; FDP Browser shows an issuer badge per sidebar token row and
issuer keys in Settings; `fdp-token list/scan` gain an ISSUER column,
`refresh` renews each token under its own issuer.  Library ABI change:
`RoleSet` and `TokenChoice` gain `issuer`.  `config/fdp.yaml` sets
`issuer: amsc` for mu2e and nova explicitly.

0.15.0: documentation website (D46) in `web/` (overview, tools, tokens, GUIs,
install for macOS/Linux/Windows, API, about, sitemap), built by
`scripts/build-website.py`, hosted at https://fdp.andrewnorman.org from a
private S3 bucket behind CloudFront (`infra/website.yaml`,
`scripts/deploy-website.py`).  Deployed 2026-10-27 (stack `fdp-website` in
us-east-1, CloudFront `E2FN3BH4BBBRBZ`) from macOS with the default credential
chain; a dedicated `fdp-deploy` profile is still the configured default for
`deploy-website.py` (pass `--profile ""` without it).  Also: XRootD
token mechanism corrected in the man pages and docs (ztn via
`BEARER_TOKEN_FILE`, not an `authz` CGI).

0.14.0: code review step 2 (D45): fdp-qt crash
at exit with a pending login, Settings save no longer persists overrides or
writes `.env`, stale-PID kill in stop-fdp-qt.sh, installed fdp-qt RPATH, test
harness no longer skips a broken extension or falls back to another build,
cwd config files of other users refused, `reconfigure` keeps the login mode,
`get` continues past a missing source, remote generate filters and XRootD
adler32, dataset location = common directory, `fdp-token list --json`
escaping, umask race, case-insensitive duplicate targets, dangling symlinks,
Qt placeholder drops and duplicate MetaCat reloads, completion glob/tilde/
`--set=` fixes, bootstrap.ps1 exit codes.  Not done: Swift (H2, stale token
state), macOS installer (H3), Windows quoting/Unicode, XRootD BEARER_TOKEN (M6).

0.13.1: fixes from a full code review (D44): FDP tokens only go to the
configured WebDAV/XRootD endpoints (not to other servers or over http://);
symlinked or foreign role cache files are not trusted; `fdp-token refresh` /
`get --force` keep the old token when htgettoken fails; `fdp-rm` with no answer
on stdin exits 10 instead of 0; failed XRootD upload verification removes the
remote copy (compiled only: no XRootD runtime on the AL2023 host); TPC
credentials are origin-bound; `transfer.verbose` redacts credentials;
`generate_remote_selection` honours nsubdirs for selected files.  Open review
items (Swift endpoint handling, macOS uninstaller, Qt/scripts/build, low
findings) are listed in the test record.

0.13.0 (PR #9): GitHub issues #1-#8 fixed, one commit
each with a regression test (D39-D43): download flush failures (#1), symlinks in
recursive uploads (#2), MetaCat/Globus credentials across redirects (#3), Qt
explicit-URL endpoint (#4), discovered-token issuer and honor_env (#5, #6),
metadata generation for selected files only (#7), stale Swift listing results
(#8).  Amazon Linux 2023 builds (FindBoost fallback).  The Swift changes (#7, #8)
were merged without being compiled (no Swift toolchain on the AL2023 host):
run `xcodebuild test` on macOS before building the next FDP Browser package.
Library ABI change: `TokenInfo` gains `issuer_alias`.

0.12.0: shell completion (D38) for zsh and bash: options and values,
subcommands, local files and remote FDP paths (listed from the server without
logging in, cached 30 s); installed by CMake and the macOS package;
`fdp-completion(7)`.  PowerShell completion not started.

0.11.0: remote working directory (D37): `fdp-cd [DIR|-]` and `fdp-pwd [--url]`;
relative remote paths in every tool resolve against it (`storage.cwd`, state
file `~/.config/fdp/cwd[.$FDP_SESSION]`, `FDP_STORAGE_CWD`, `--cwd`);
`fdp-ls` without PATH lists it; `fdp-get SRC` / `fdp-put SRC` default DEST to
the local `.` / the remote working directory.  Non-breaking: until `fdp-cd` is
used, relative paths are still taken under `/amsc`.  Also: "is a directory"
errors now say `use -R`, and USAGE.md examples no longer use the rejected `-r`.

0.10.0: command-line change (D36): `--role` has no short form, recursion is
`-R`/`--recursive` in fdp-ls/get/put/rm, and `-r` is rejected everywhere with
a message naming both.  Scripts using `fdp-token get -r ROLE` or
`fdp-get -r DIR` must change.

0.9.1: token discovery (D31, D32): tokens from plain htgettoken runs (e.g.
`novaendwrite` in `/tmp/bt_u503`) are listed by `fdp-token scan`, both GUIs
and `fdp-diag`, and used for paths their scopes cover; GUIs rescan every 15 s
and can renew one or all tokens; `fdp-token refresh`.  Path tooltips in both
GUIs and `fdp-token which PATH` name the token an operation would use and why
(D33); the FDP Browser sidebar no longer shrinks below 240 pt (D34).

Linux: AlmaLinux 8.10 build without root (conda-forge toolchain, Python 3.9,
XRootD 5.8, Qt 6.9) passes all automated suites and the anonymous live checks;
interactive authenticated tests (Kerberos and device-flow tokens, discovery,
XRootD, upload/remove, live pytest, fdp-qt over X11, MetaCat, Fermi SSO
Kerberos) pass as well; see `docs/TEST_LINUX_AL8.md`.

## Open items

1. amscana token/scopes; a production MetaCat declaration test (namespace containing "test").
2. `/amsc` currently has no `mu2e` or `nova` directories.
3. htgettoken on Windows 11 obtains tokens (duneread verified 2026-10-27); fdp-qt builds and starts there; the Windows build needs CI confirmation.
4. Globus: the default client id is the public AmSC one; register an own native app if preferred.
5. P9 packaging: Linux RPM/tarball and Windows installer; macOS notarization
   (`notarytool` answers HTTP 403 "A required agreement is missing or has
   expired" until the agreement is accepted at developer.apple.com); macOS 14
   compatibility needs dependencies built for 14.
