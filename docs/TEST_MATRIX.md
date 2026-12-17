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

### 0.20.2: FDP storage root CA (2026-12-17)

| Check | Result |
|---|---|
| Ubuntu 24.04 arm64 container, system libcurl: anonymous listing and two downloads from production (failed with 0.20.1) | pass |
| Same: refused with `transfer.ca_file` set to Ubuntu's bundle, and when `amsc.fnal.gov` is not the configured endpoint | pass |
| CppUnit 40: fingerprint of the certificate, scope | pass |
| 0.20.1 installed from TestPyPI on macOS 15, Ubuntu 22.04, Ubuntu 24.04 arm64: dependencies, 15 commands | pass |

### 0.20.1: wheels (2026-12-17)

| Check | Result |
|---|---|
| macOS 26 arm64, wheel for 14.0 built from the sdist, installed in a clean venv: `test_wheel.py` (dependencies, 15 commands without activated venv, htgettoken found, HTTPS) and pytest against the installed programs: 107 passed, 12 skipped; also after delocate | pass |
| Linux x86_64/aarch64, macOS arm64, Python 3.9-3.15 | CI, `.github/workflows/pypi.yml` |

### 0.20.0: security review issues (2026-12-16, macOS 26 arm64)

`tests/python/test_security.py` (32 tests) and `SecurityTest` (CppUnit).  On the
0.19.0 code 28 of the 32 failed; the other 4 cover behaviour that must stay, and
#10, which is specific to Windows.

| Check | Result |
|---|---|
| pytest (mock servers) 112 passed, CppUnit 39 | pass |
| Same with AddressSanitizer and UndefinedBehaviorSanitizer (no XRootD, OpenMP, Python) | pass, no reports |
| HTTP/2 trace against a local h2 server | pass, no token in the output |
| Live, anonymous: `fdp-ls -R /amsc/public` (359247 entries) with the listing check | pass |
| fdp-qt built against this version, QtTest | pass |
| XRootD with a token (live) after the token selection change | **not run: no cached token** |
| Windows 11: #10 | CI only, see the pull request |

### 0.19.0: GUIs moved to Fermi-Data-Platform-GUI (2026-12-16)

GUI results from here on are in that repository.

| Check | Result |
|---|---|
| macOS 26 arm64, `./bootstrap.sh`: ctest 3/3 (CppUnit, C ABI, pytest mock) | pass |
| `cmake --install` into a scratch prefix: 15 tools, libfdp, headers, man pages, completion | pass |
| `bootstrap.sh --with-qt` exits 2 and names the GUI repository | pass |
| Built as a submodule of the GUI repository (`add_subdirectory`), macOS | pass |
| Ubuntu 24.04 arm64 container, CMake without XRootD: ctest | pass (3/3) |
| Windows 11 | not run |

### 0.18.1: application icon FDP-v2 (2026-11-30, macOS 26.7.2, worktree feature/icon-v2)

| Check | Result |
|---|---|
| FDP Browser Release build (xcodegen + xcodebuild); compiled `AppIcon.icns` vs `fdp-v2.icns` at 256 px: RMSE 0; `CFBundleIconName` AppIcon | pass |
| fdp-qt.app: `Contents/Resources/fdp-v2.icns`, `CFBundleIconFile` = fdp-v2.icns; `qrc_fdp_qt_icons` compiled and linked | pass |
| ctest 4/4 (CppUnit, C ABI, pytest mock, QtTest) | pass |
| XCTest 15/15 (incl. `testAppVersionMatchesLibfdp` = 0.18.1, after re-running CMake configure: VERSION is read at configure time only); bundle Frameworks holds libfdp 0.18.1 only | pass |
| Windows `.rc` icon / Linux window icon | not run (no Windows/Linux Qt build in this change) |

### 0.18.0 release: merge of feature/role-issuers (0.16.0) into 0.17.2 + FDP Browser work (2026-11-19, macOS 26.7.2)

| Check | Result |
|---|---|
| Conflicts resolved: `token.cpp` (full-lifetime fetch kept, error names `ISSUER:ROLE`), `config/fdp.yaml` (aligned map + `novaend` + `issuer: amsc` for mu2e/nova), `project.yml` (version from VERSION), VERSION 0.18.0, docs, tests (both sets kept) | done |
| Semantic fix found after the merge: FDP Browser *Clear token* passed the bare role; now `ISSUER:ROLE` like Get/Renew; `testDestroyToken` also clears `amsc:duneread` | pass |
| ctest 4/4; pytest 80 + 7 skipped (issuer tests and 0.17.x/0.18.0 tests together); XCTest 15/15 | pass |
| Live: `fdp-token refresh` renews 8 `amsc:` roles to 3h00m; `list` shows the ISSUER column; `which /amsc/nova` → `amsc:novaread` | pass |

### 0.18.0: FDP Browser context menus (2026-11-19, macOS 26.7.2, worktree feature/browser-context-menus)

| Check | Result |
|---|---|
| XCTest 13/13, new: `testDestroyToken` (own cache file removed, `tokenStatus` then nil, second clear not an error), `testDeleteNeedsConfirmation` (request, cancel) | pass |
| No new compiler warnings (only the existing `CGWindowListCreateImage` deprecation) | pass |
| Menus used by hand: file Delete... with confirmation, Clear token, Renew all tokens | not run |
| Per-window state (D53): XCTest 14/14 incl. `testWindowsAreIndependent` (two BrowserStates on one AppModel: directory, listing, selection, history, pending delete independent; activePath follows the key window); app launched with `--path /amsc/mu2e --screenshot`: lists the directory, no missing-environment crash | pass |
| App version (D54): `testAppVersionMatchesLibfdp` (CFBundleShortVersionString = libfdp = 0.18.0); bundle `Frameworks` holds only libfdp 0.18.0; signature valid; XCTest 15/15 | pass |
| Several windows and tabs used by hand | not run |

### 0.17.2: full-lifetime Renew (2026-11-19, macOS 26.7.2, worktree feature/fresh-renew)

| Check | Result |
|---|---|
| `test_force_gets_a_newly_issued_full_lifetime_token`: fake htgettoken with vault's per-role cache; plain get takes the cached token (`--minsecs=360`); `--force` with a local token sends `--minsecs=10740` and gets a new token; `--force` without one learns the lifetime and retries once; `refresh` sends 10740 | pass |
| ctest 4/4 (CppUnit, C ABI, pytest incl. the new test, QtTest); XCTest 11/11 (FDP Browser) | pass |
| Live (htvaultprod): `fdp-token get --force` novaread 2h53m → 2h59m, mu2ewrite expired → 3h00m; Python `FDP.token("novawrite", force=True)` → 10800 s | pass |
| GUI buttons clicked by hand (fdp-qt Renew, FDP Browser Renew) | not run (same library call as above) |

### 0.17.1: AlmaLinux 9.8, mu2e-mgr-01.fnal.gov (2026-11-19, shared account mu2eshift)

Host: AlmaLinux 9.8, GCC 11.5, Python 3.9.25, Boost 1.75, XRootD client 5.9.6 (OSG 25), Qt 6.6.2 (system),
libcurl 7.76.  Installed by the user with sudo: `boost-devel`, `boost-json` (not pulled in by boost-devel:
libboost_json.so dangled and the link failed), `cppunit-devel`, `pybind11-devel`,
`xrootd-client-devel-5.9.6-1.1.osg25.el9` (pinned to the installed client).  Everything else in
`~/anorman-fdp/` (source from `git archive 0.17.0`, venv, build); no dotfiles touched.

| Check | Result |
|---|---|
| `./bootstrap.sh --with-qt`: 0 warnings; ctest 4/4; pytest 74 + 9 skipped (7 live, 2 zsh not installed) | pass |
| `fdp-diag`: WebDAV 207, clock 0 s, MetaCat 4.1.6, AmSC data API ok | pass |
| Tokens through Kerberos (ticket in a dedicated cache, credkeys in a private `HTGETTOKENOPTS=-c` directory): novaread, novawrite, mu2eread, mu2ewrite, duneread; scopes as on macOS | pass |
| `fdp-tree`/`fdp-ls` of `/amsc/nova`, `/amsc/mu2e`, `/amsc/dune` over WebDAV and XRootD; same entries on both | pass |
| Round trip in `/amsc/{nova,mu2e}/fdp-test-anorman-20261119` (17 checks each): fdp-cp rename / several / `-R -j 8`, exists → 6, `--replace`, `--skip-existing`, no DEST → 2, adler32 = dCache, `fdp-tree --json --du` (7 files, 5 605 632 B), WebDAV tree = XRootD tree, `fdp-get -R` byte-identical, XRootD put/get, `FDP.walk`, `fdp-rm -Rf` | pass after the fix below (3 script errors, no tool errors) |
| Live pytest `--live` incl. `test_write_cycle` with `FDP_LIVE_SCRATCH=/amsc/nova` and `/amsc/mu2e` | 7/7 pass |
| bash 5.1 completion (`fdp-tree`, `fdp-cp` registered; remote completion of `/amsc/mu2e/`) | pass; zsh not installed |
| fdp-qt offscreen screenshot: role mu2eread chosen for `/amsc/mu2e`, listing DAQ/ Offline/ | pass |

**Bug found and fixed (0.17.1, D50):** XRootD uploads and downloads failed for every *relative* local
path (`b.dat`: `[ERROR] Invalid arguments`; `./b.dat`: `[FATAL] Invalid address (source)`), because
`XrdCl::CopyProcess` parses the local end as a URL.  Present since the XRootD backend was written; earlier
live XRootD tests used absolute paths.  Fix: `local_url()` makes the local path absolute.  Verified on the
host: relative, `./`, `-R` into a new directory, download to a relative name.  No automated regression test
(no XRootD server in the mock suite).

### 0.17.0: fdp-tree, fdp-cp, Client::walk (2026-11-19, macOS 26.7.2 arm64, Apple clang 21)

| Check | Result |
|---|---|
| `ctest --test-dir build`: unit, C ABI (now incl. `fdp_walk` network-error mapping), CLI/Python pytest, QtTest | 4/4 pass |
| pytest (mock dCache) | 76 pass, 7 skipped (`--live`) |
| New tests: `test_tree_layout_and_options` (ASCII/UTF-8 layout, sort, `-a`, `--dirsfirst`, `-d`, `-L`, `--du` with `-` and `N+`, `-f`, `-L 0` usage error), `test_tree_json`, `test_tree_unreadable_subdirectory` (403 on a subdirectory: marked, exit 12; missing root: exit 5, no report), `test_tree_defaults_to_fdp_cd_directory`, `test_cp_requires_destination` (exit 2 without DEST, rename, exists → 6, several sources → directory, `-R` with relative DEST), `test_walk` (Python: pre-order, `max_depth`, errors dict) | pass |
| Live (production, read only): `fdp-tree /amsc/public/treasure/aoj` (1 dir, 80 files), `-L 2 -H --du -D --dirsfirst /amsc/public`, `-d --charset ascii /amsc/public/treasure` (867 dirs), `--json`; `fdp-tree /amsc/nova`, `/amsc/mu2e` with novaread/mu2eread (empty areas) | pass |
| Live `fdp-cp`: argument checks and `-n` dry run to `/amsc/mu2e/` | pass; **real upload not run** (no write test against production yet) |
| Man pages `fdp-tree.1`, `fdp-cp.1`, `libfdp.3`, `fdp_c.3`, `fdptools.3`, `fdp-completion.7`: `mandoc -T lint` | no errors/warnings |
| Completion scripts `bash -n`, `zsh -n`; `fdp-tree --complete-options` | pass |
| Linux, Windows 11 | not run for 0.17.0 (no platform-specific code except the Windows console code-page check in `fdp-tree --charset auto`) |

Test-environment fixes found on the way: `build/` had `FDP_BUILD_TESTS=OFF`, so ctest ran stale
binaries from 2026-10-23 (the unit test segfaulted against the current libfdp); re-enabled.  A
scikit-build-core editable install of fdptools 0.11.0 in `venv/` shadowed `build/python` through its
meta-path finder, so the Python API tests were importing the 0.11.0 extension; uninstalled, and
`test_python_api.py` now refuses to run when `fdptools._native` is not from the build under test.

### 0.15.0: website (2026-10-27; built on Amazon Linux 2023, deployed from macOS)

| Check | Result |
|---|---|
| `scripts/build-website.py`: 9 pages, sitemap.xml, robots.txt, assets, screenshots | pass |
| HTML nesting of every page; 176 internal links and anchors resolve | pass |
| Examples checked against the code: `--help` of every tool, live `fdp-stat` output, Python binding signatures | pass |
| `infra/website.yaml` cfn-lint 1.58.0 (`--regions us-east-1`, macOS) | pass, no findings (the host run had hung) |
| CloudFormation pre-deployment validation (change set `fdp-website-initial`, 8 resources added) | pass, no findings |
| Stack `fdp-website` (us-east-1), deployed 2026-10-27 from macOS with the default credential chain (IAM user `andrew`) | CREATE_COMPLETE |
| ACM certificate for fdp.andrewnorman.org (DNS-validated) | ISSUED, valid to 2027-05-12 |
| Upload (16 objects to `fdp-andrewnorman-org-website`), invalidation of `/*` | pass |
| `https://fdp.andrewnorman.org/` through CloudFront `E2FN3BH4BBBRBZ`: 200 `text/html`, valid certificate; unknown page 404; `http://` 301 to `https://` | pass |
| Security headers: HSTS 2 y, CSP `default-src 'none'`, `X-Frame-Options: DENY`, `nosniff`, referrer policy | pass |
| Direct S3 access to the bucket | 403 (private, OAC only) |
| Route 53 answer for fdp.andrewnorman.org (`test-dns-answer`, A and AAAA) | NOERROR, CloudFront addresses |

### 0.14.0: code review step 2 (2026-10-27, Amazon Linux 2023)

New regression tests (each fails on 0.13.1 unless noted): `test_get_continues_past_a_missing_source`,
`test_put_recursive_reports_dangling_symlink`, `test_token_list_json_is_valid_with_quotes`,
`test_remote_generate_skips_hidden_and_metadata_like_local`, `test_reconfigure_keeps_login_mode`,
`test_bash_completion_no_glob_and_tilde`, `test_zsh_completion_set_value_and_tilde`,
`FdpQtTest::settingsSaveWritesOnlyEdits` (new API).  Manual: stop-fdp-qt.sh leaves a stale-PID process alone and
still stops fdp-qt; cwd `config/fdp.yaml` owned by `nobody` is refused (exit 3), `--config` still reads it;
installed fdp-qt resolves libfdp and ~/Qt without LD_LIBRARY_PATH (RUNPATH `$ORIGIN/../lib64:~/Qt/.../lib`).
`test_declare_flow` now expects the common directory as dataset location.  zsh 5.9 installed on the host, so the
zsh completion tests run here.  Not tested: macOS bundle RPATH, bootstrap.ps1 (no PowerShell), XRootD adler32
fallback (no server), fdp-qt exit-time race (M9, by inspection).
Totals: ctest 4/4, pytest 70 passed + 7 skipped (live), CppUnit 33, QtTest 9.

### 0.13.1: code review fixes (2026-10-27, Amazon Linux 2023)

| Finding | Regression test | Fails on 0.13.0 | Result |
|---|---|---|---|
| selected files ignore nsubdirs | `test_generate_selection_nsubdirs_for_selected_files` | yes | pass |
| H1 tokens sent to any server / http | `test_tokens_only_sent_to_configured_endpoint`, `LocationTest::origins` | yes | pass (WebDAV); XRootD path compiled only |
| M1 symlinked role cache trusted | `test_symlinked_role_cache_is_not_trusted` | yes | pass |
| M2 `--force` deletes token before htgettoken | `test_forced_refresh_keeps_token_until_htgettoken_succeeds` (fake htgettoken) | yes | pass |
| M3 `fdp-rm` no answer exits 0 | `test_rm_without_answer_removes_nothing_and_fails` | yes | pass |
| verbose trace prints tokens | `test_verbose_trace_redacts_credentials` | yes | pass |
| M5 XRootD bad upload left in place | none (no XRootD server) | n/a | compiled against XRootD 6.2.0 (conda-forge); not run |
| M8 TPC credentials follow redirects | covered by the origin_headers tests (D40) | n/a | pass |

Also fixed in the mock: `_deny()` after `do_PROPFIND` read the request body twice and hung.
Totals on AL2023: ctest 4/4 (fdp-qt-tests 8, C ABI, pytest 62 passed + 8 skipped, CppUnit 33).

### 0.13.0: GitHub issues #1-#8 (2026-10-27, Amazon Linux 2023, PR #9)

Host: claude.andrewnorman.org (EC2, AL2023, kernel 6.18), GCC 11.5, CMake 3.22, Python 3.9.25,
Boost 1.75 / yaml-cpp 0.6.3 / CppUnit 1.15 / libcurl 8.21 / OpenSSL 3.5 from AL2023 packages,
Qt 6.11.3 via aqtinstall in ~/Qt, no XRootD (not packaged for AL2023), no zsh, no Swift.
Build dir `build-al2023/`, venv `venv-al2023/` (the macOS `build/` and `venv/` are left alone).

| Issue | Regression test | Fails on old code | Result |
|---|---|---|---|
| #1 flush failure accepted | `test_get_fails_when_buffered_flush_fails` (RLIMIT_FSIZE 10, SIGXFSZ ignored) | yes: exit 0, 10 bytes, "done" | pass |
| #2 symlink escapes upload root | `test_put_recursive_symlinks_stay_in_destination`, `test_generate_local_symlink_stays_in_remote_path` | yes: `/amsc/dune/sibling.txt`, `/ancestor.txt` | pass |
| #3 MetaCat token on cross-origin redirect | `test_redirect_credentials.py` (2 tests) | yes: token sent to the other origin | pass |
| #4 Qt drops explicit URL endpoint | `FdpQtTest::remoteBrowserKeepsExplicitEndpoint` (mock dCache + closed default port) | yes: path became `/amsc/public/dune` | pass |
| #5 other issuer's token reused | `test_discovered_token_must_match_issuer`, `TokenTest::role_inference` | yes: exit 0 with `_other_duneread` | pass |
| #6 honor_env=false ignored | `test_honor_env_false_ignores_bearer_token_file` | yes: reason "mapped" | pass |
| #7 siblings validated/hashed | `test_generate_selection_touches_only_selected_files` | n/a (new API) | pass; Qt dialog compiled, Swift not compiled |
| #8 stale Swift listing failure | `NavigationTests` (XCTest, 3 tests) | not run | **not compiled or run: merged untested, run xcodebuild test on macOS** |

Totals on AL2023: ctest 4/4 (fdp-qt-tests 8, C ABI, CLI/Python pytest 56 passed + 8 skipped [7 live, 1 zsh], CppUnit 32).

### 0.12.0 additions (2026-10-26, macOS 26 arm64; zsh 5.9, bash 3.2.57)

| Suite | Test | Result | Covers |
|---|---|---|---|
| CLI end-to-end | `test_complete_options` | pass | option table format (`-j`/N, `--cwd`/DIR, `webdav\|xrootd`, switches), hidden options not listed |
| CLI end-to-end | `test_complete_remote` | pass | absolute, relative to fdp-cd and `--cwd`, `../`, URL, names with spaces, dot files, protected dir without token → empty and quick, with `BEARER_TOKEN` → listed, dead server → empty < 10 s |
| CLI end-to-end | `test_complete_cache` | pass | 0700 cache dir, cached listing reused, `FDP_COMPLETE_TTL=0`, group/world-accessible cache dir ignored |
| CLI end-to-end | `test_complete_roles_and_keys` | pass | roles map + `--set`, config keys |
| bash script | `test_bash_completion` (function-level, bash 3.2, no bash-completion) | pass | remote/local by position, option names and values, `--opt = VALUE` split, `--set` keys, roles, subcommands, `which PATH`, fdp-cd dirs only |
| zsh script | `test_zsh_completion` (interactive `zsh -f` on a pty) | pass | remote insert incl. escaped space, options, alternatives, `--cwd=`, `--set` keys, subcommands, fdp-put local then remote |
| live (manual) | zsh + bash against amsc.fnal.gov public area | pass | `public/tr` → `public/treasure/`, `PCDF\ Test/`, URL prefix, ~0.3 s uncached |

Not yet run for 0.12.0: bash 4/5 with bash-completion 2.x (Linux), zsh on Linux, Windows (no PowerShell completion).

### 0.11.0 additions (2026-10-26, macOS 26 arm64, AppleClang, worktree build without Qt)

| Suite | Test | Result | Covers |
|---|---|---|---|
| libfdp unit | `LocationTest::working_directory` | pass | `storage.cwd` absolute/relative/`.`/`..`, absolute paths and URLs unaffected, empty = base_path, `set/get storage.cwd` |
| CLI end-to-end | `test_cd_pwd_and_relative_paths` | pass | fdp-cd relative/absolute/URL/`-`/no-arg/--no-check/--json; not-a-directory (2) and missing (5) leave state alone; fdp-pwd --json source; fdp-ls default; fdp-get/put one-argument forms; stat/mkdir/rm relative; precedence `--cwd` > `FDP_STORAGE_CWD` > state file; `FDP_SESSION` separate files; foreign-endpoint URL rejected |
| all ctest suites | c-api, cli-mock (pytest incl. Python API), unit | 3/3 pass | fdp-qt-tests not built in this run (no Qt changes) |

Not yet run for 0.11.0: Linux (AL8/AL9), Windows (`%APPDATA%\fdp\cwd`), live production check of `fdp-cd` into a token-protected directory (anonymous: `fdp-cd public/treasure/aoj/data && fdp-ls -l` against amsc.fnal.gov passes).

## Platform / toolchain matrix

| Platform | Compiler | Python | XRootD | Qt | Build | Tests | Notes |
|---|---|---|---|---|---|---|---|
| macOS 26.6 arm64 | AppleClang 17 | 3.12.1 | 6.2.0 | 6.11.3 (aqt) | pass | all suites pass | development machine |
| macOS 26.6 arm64 | AppleClang 17 | 3.9.6 (system) | 6.2.0 | - | pass (bindings) | 40 pytest pass | Python 3.9 compatibility check |
| macOS 14 (deployment target) | - | - | - | - | builds for 14.0 | - | Homebrew dylibs target 15/26: rebuild deps for distribution (P9) |
| Linux (AlmaLinux 9 / Ubuntu 24.04) | GCC | 3.9 / 3.12 | distro | qt6-base | CI | CI | `.github/workflows/ci.yml`; not yet run |
| Linux AlmaLinux 9.8 x86_64 (mu2e-mc1-worker-01, distro RPMs) | GCC 11.5 | 3.9.25 | 5.9.6 (OSG) | qt6-qtbase 6.6.2 | pass (0 warnings, ctest 4/4, pytest 42) | anonymous live pass; interactive J1-J11 pass (tokens, XRootD 5.9.6, upload, -R round trip, live pytest, fdp-qt over X11 incl. Get token/Renew/transfer, MetaCat login + MQL query, Fermi SSO password login to DocDB): J1-J13 pass | `docs/TEST_LINUX_AL9.md` (2026-10-20) |
| Linux AlmaLinux 8.10 x86_64 (novadaq-near-gateway-01, no root) | GCC 15.3 (conda-forge) | 3.9 | 5.8.4 (conda-forge) | qt6-main 6.9.2 | pass (ctest 4/4, pytest 41) | pass: anonymous and authenticated (tokens, XRootD, upload, MetaCat, fdp-qt over X11, SSO Kerberos) | `docs/TEST_LINUX_AL8.md` (2026-10-20) |
| Amazon Linux 2023 x86_64 (ccs cloud host) | GCC 11.5 | 3.9.25 | - (not packaged) | 6.11.3 (aqt) | pass (0 warnings; FindBoost fallback, no BoostConfig.cmake) | ctest 4/4, pytest 56 (+8 skipped) | 2026-10-27, issues #1-#8 branch |
| Linux AlmaLinux 9.8 x86_64 (mu2e-mgr-01, account mu2eshift) | GCC 11.5 | 3.9.25 | 5.9.6 (OSG 25) | qt6-qtbase 6.6.2 | pass (0 warnings, ctest 4/4, pytest 74) | live: tokens via Kerberos, WebDAV + XRootD read/write in nova and mu2e, live pytest 7/7, fdp-qt | 2026-11-19, 0.17.0 + XRootD relative-path fix (0.17.1) |
| Windows 11 Home 26200 x64 | MSVC 14.44 (VS 2022 BuildTools 17.14) | 3.13.12 | off (WIN32 default) | not built | pass (0 errors) | ctest 3/3, pytest 37 pass / 4 skip | `docs/TEST_WINDOWS11.md` (2026-10-22, branch fix/windows-11-compat at its 0.10.0 base); needed `NOMINMAX`, no vcpkg `pybind11`, and `bootstrap.ps1` now propagates exit codes |
| Windows 11 Home 26200 x64 | MSVC 14.44 (VS 2022 BuildTools 17.14) | 3.13.12 | off (WIN32 default) | qtbase 6.11.2 (vcpkg) | pass (0 errors) | ctest 4/4 incl. fdp-qt-tests 7/7; fdp-diag ok; `fdp-token get --role duneread` (htgettoken 2.6, CILogon device flow) pass; fdp-qt window starts | 2026-10-27 (same branch, 0.10.0 base); Qt platform/style plugins copied next to the exe post-build (vcpkg applocal copies DLLs only; without them fdp-qt cannot start and fdp-qt-tests hangs) |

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

## macOS packaging (2026-10-14, 0.9.0, macOS 26.7 arm64)

| Check | Result |
|---|---|
| `scripts/package-macos.sh --build` (ad-hoc) and with Developer ID Application + Installer identities | pass; pkg/dmg/zip 23 MB each; 15 libraries bundled; minimum macOS 26.0 (from Homebrew openssl@4/xrootd) |
| `otool -L` of every Mach-O in the bundle: only `/usr/lib`, `/System`, `@rpath` | pass (enforced by the script) |
| Staged `Helpers/fdp-ls -r duneread root://amsc.fnal.gov//amsc/dune` with `env -i PATH=/usr/bin:/bin`, `DYLD_PRINT_LIBRARIES` | pass: expired token renewed by the bundled htgettoken (Kerberos), XRootD plugins loaded from `Contents/Frameworks`, nothing from `/opt/homebrew` |
| Same with the Developer ID (hardened runtime) build; bundled htgettoken Kerberos fetch | pass |
| `FDP Browser` executable started with an empty environment (ad-hoc and Developer ID) | pass, no Homebrew or build-tree libraries loaded |
| CLI through a symlink (as `/usr/local/bin/fdp-diag`): finds `Helpers/htgettoken`, all checks ok | pass |
| `pkgutil --expand` + CLI postinstall into a scratch volume: links, man pages, manifest | pass |
| `pkgutil --check-signature` (Developer ID Installer, timestamp) | pass |
| `spctl --assess` | rejected: "Unnotarized Developer ID" (expected; notarization pending) |
| 2026-10-21, 0.10.0: `package-macos.sh --build` with Developer ID Application/Installer and `FDP_NOTARY_PROFILE=readmd-notary` (Apple agreement renewed) | pass: zip, dmg, pkg each "Accepted" by the notary service and stapled |
| `spctl --assess` of the pkg (install), dmg (open) and the app from the zip (execute) | pass: "accepted, source=Notarized Developer ID"; `stapler validate` ok |
| 2026-10-21: new Developer ID certificates from the **G2** intermediate (Application 8DC0A32B…, Installer DF7902E7…, valid to 2027-11-20; the earlier pair and the original intermediate expire 2027-02-01). Notarized build selecting them by SHA-1 (`FDP_SIGN_IDENTITY` / `FDP_INSTALLER_IDENTITY`), output `dist/g2-test` | pass: zip, dmg, pkg accepted and stapled; spctl "Notarized Developer ID" for all three; app, dmg and pkg leaves are the G2 certificates; signing by name is ambiguous while the old identities remain in the keychain |
| `fdp-uninstall --dry-run` | pass |
| Installation into `/Applications` with `installer` (needs sudo) | not run |

## Token discovery (2026-10-19, 0.9.1)

| Check | Result |
|---|---|
| CppUnit `role_inference`, `discovery` (fdp_bt file, bt_u<uid>, ignored bt_u<uid>x and non-JWT, cached() fallback, scope-aware read with fetching disabled) | pass (31 tests) |
| pytest `test_token_scan_uses_plain_htgettoken_output` (scan text/JSON, `fdp-ls /amsc/novaend` with htgettoken unavailable, fdp-diag) | pass (25 CLI tests) |
| Live: `htgettoken -a htvaultprod.fnal.gov -i amsc -r novaendwrite --headless` → `/tmp/bt_u503`; `fdp-token scan` lists novaendwrite with scopes `storage.read/modify:/amsc/novaend` | pass |
| Live: `fdp-ls /amsc/novaend` WebDAV and XRootD (empty directory, exit 0) with no novaendread token | pass |
| Live: `fdp-diag /amsc/novaend`: read "covered by the novaendwrite token in /tmp/bt_u503" | pass |
| FDP Browser sidebar (screenshot): novaendwrite row, novaend project; XCTest 7/7 | pass |
| fdp-qt (offscreen screenshot): Renew/Rescan buttons; `-r /amsc/novaend` selects novaendwrite; QtTest | pass |
| GUI "Renew" of a role (runs htgettoken) | not run (would start a login if the vault token expired) |

## Token choice tooltips (2026-10-19, 0.9.1)

| Check | Result |
|---|---|
| CppUnit `discovery`: `choose()` reasons scope / mapped / anonymous / missing / fetch, summary text, JSON `token:null` | pass (31 tests) |
| C ABI `fdp_token_for` (anonymous public read, dunewrite for a write) | pass |
| pytest: `fdp-token which` text and `--json` (scope for read, mapped for write) | pass |
| XCTest `testTokenFor` (decoding, summary) | pass (8/8) |
| Live `fdp-token which`: `/amsc/novaend` read → novaendwrite (/tmp/bt_u503, scope); `/amsc/dune` → duneread (roles map); `/amsc/mu2e` → htgettoken would run; `--protocol xrootd /amsc/public` → novaendwrite (`storage.read:/amsc/public`) | pass |
| FDP Browser sidebar at default size (screenshot): role names and lifetimes untruncated | pass |
| Tooltip display on hover (Swift `.help`, Qt `ToolTipRole`) | not verified by screenshot (tooltips are not captured); same libfdp call as `fdp-token which` |

## Xcode CMake pre-build phase (2026-10-20, 0.9.1)

| Check | Result |
|---|---|
| `touch src/cpp/core/token.cpp`, xcodebuild only: token.cpp recompiled, libfdp relinked, minos unchanged (26.0, Xcode's 14.0 not leaked) | pass |
| No-change xcodebuild (phase runs, "Built target fdp") | pass (4 s total) |
| `FDP_SKIP_CMAKE=YES` | pass (phase skipped) |
| `FDP_BUILD_DIR` = unconfigured directory: build fails with the `cmake -S ... -B ...` hint | pass |
| XCTest via xcodebuild test | pass (8/8) |
| Interactive ⌘R in the Xcode GUI | not run (same build phases as xcodebuild) |

## Live checks still pending

| Check | Needs |
|---|---|
| amscana token and its scopes | `fdp-token get --role amscana` |
| `fdp-meta declare` into a namespace containing "test" | user decision (writes to the production catalog) |
| `fdp-tpc` fndcadoor → amsc | dune issuer + dunewrite |
| `fdp-globus login -C fdp_public -C nersc --domain nersc.gov`; submit/status | Globus + NERSC account |

## `-r` removal (2026-10-20, 0.10.0)

| Check | Result |
|---|---|
| pytest `test_dash_r_is_rejected_everywhere`: fdp-get/put `-r`, fdp-rm `-rf`, fdp-ls `-r ROLE`, fdp-token `get -r ROLE` exit 2 naming `--role` and `-R` | pass |
| Existing CLI tests converted to `-R` / `--role` (recursive put/get, rm -n -R / -Rf, token path/get --role) | pass |
| `--help` of fdp-get/put/rm/ls: `-R [ --recursive ]`, `--role ROLE` without short form | pass |
| macOS: ctest 4/4, XCTest 8/8 at 0.10.0 | pass |
| AlmaLinux 8.10 gateway (`docs/TEST_LINUX_AL8.md` R1): rebuild at 0.10.0, 0 warnings, ctest 4/4, `fdp-token get -r duneread` rejected | pass |
| AlmaLinux 8.10 gateway R2: `--role` tokens, `-R` get/put/ls round trip and `-Rf` removal against production | pass |

## Per-project token issuers (2026-11-13, 0.16.0, macOS 26 arm64)

| Check | Suite | Result |
|---|---|---|
| `roles.<project>.issuer`: unset inherits `token.issuer`, YAML, `FDP_ROLES_MU2E_ISSUER`, `:` rejected, YAML round trip keeps explicit issuers only | CppUnit `ConfigTest::role_issuers` | pass |
| `spec()`: `ISSUER:ROLE`, `:ROLE`, `ISSUER:`, bare role via the roles map, ambiguity error; `spec_for()` per project; forced `token.role` qualified; one cache file per (issuer, role); `issuers()` | CppUnit `TokenTest::issuer_specs` | pass |
| `amsc:novaread` and `nova:novaread` on disk together: no cross-issuer reuse by `cached()` or by the `choose()` scope fallback (a `nova` token with `storage.read:/` is not used for `/amsc/nova`); switching `roles.nova.issuer` switches the token; `fdp_bt_*` names with `_` in the issuer | CppUnit `TokenTest::same_role_two_issuers` | pass |
| htgettoken receives `-i amsc -r novaread` (bare), `-i nova` (`nova:novaread`), `-i mu2e` (`--role mu2eread -i mu2e`), `-i nova -r novawrite` (`--for /amsc/nova/x -w` with `FDP_ROLES_NOVA_ISSUER=nova`) | pytest `test_role_issuers_reach_htgettoken` (fake htgettoken) | pass |
| `fdp-token list` ISSUER column and JSON `ref`; ambiguous bare role names both candidates; `which --json` issuer/ref; `fdp-ls --complete-roles` bare and qualified | pytest `test_role_issuers_in_listings` | pass |
| Python: `RoleSet.issuer`, `TokenSpec`, `spec`, `spec_for`, `issuers`, `TokenChoice.issuer/ref` | pytest `test_role_issuers` | pass |
| fdp-qt Settings: Issuer column shown, edited, saved; bad name rejected | QtTest `settingsRolesIssuerColumn` | pass |
| FDP Browser: `fdp_roles` issuer/`read_ref`; `tokenFor` ref follows `roles.nova.issuer` | XCTest `testRoles` | pass (11/11) |
| Full suites | ctest (CppUnit 38, C ABI, QtTest), pytest 73 + 7 live skipped, XCTest 11 | pass |
| Linux (AL8/AL9/AL2023), Windows 11 | — | not run for 0.16.0 |
| Live: `fdp-token get --role amsc:novaread` / `amsc:mu2eread` against htvaultprod | needs the user's login | not run |
