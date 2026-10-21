# Linux test record: AlmaLinux 9.8 (mu2e-mc1-worker-01)

Platform test of fdp-tools 0.10.0 (tag `0.10.0`, commit `5003482`) with the
**distro toolchain** (the `bootstrap.sh --install-deps` path).  Status:
**automated checks pass** (2026-10-21); interactive J1-J13 pass (Andrew
Norman, 2026-10-21).  J12 needed two corrections to the
checklist itself (a literal `<ns>:<ds>` placeholder, then a table-escaped
`\|` pasted into the shell); no defect in fdp-meta.

## Host

| Item | Value |
|---|---|
| Host / account | `anorman@mu2e-mc1-worker-01.fnal.gov`; `novadaq@` refused the Kerberos principal (not in that account's `.k5login`), so the user's own account is used |
| OS | AlmaLinux 9.8, kernel 5.14.0-687, glibc 2.34, x86_64, 16 cores, 62 GB; home on NFS (`mu2e-mc1-worker-17:/nfshome`) |
| Toolchain | system gcc 11.5.0, cmake 3.31.8, Python 3.9.25, Boost 1.75.0 |
| Repos | AppStream, BaseOS, CRB, EPEL 9, OSG (XRootD); repo.anaconda.com blocked |
| sudo | passwordless; RPM installation approved by Andrew Norman on 2026-10-20 |

## System packages installed (2026-10-20)

`sudo dnf install -y gcc-c++ cmake make libcurl-devel openssl-devel boost-devel boost-json yaml-cpp-devel cppunit-devel pkgconf-pkg-config python3-devel pybind11-devel krb5-devel xrootd-client-devel qt6-qtbase-devel`
: 31 packages, 32 MB download, 154 MB installed.  Already present: gcc-c++,
cmake, make, openssl-devel, boost-devel, pkgconf-pkg-config, python3-devel,
krb5-devel.  Log: `~/anorman-fdp/dnf.log`.

| Package | Version |
|---|---|
| libcurl-devel | 7.76.1 |
| yaml-cpp-devel | 0.6.3 |
| cppunit-devel | 1.15.1 |
| pybind11-devel | 2.10.4 |
| xrootd-client-devel | 5.9.6 (OSG 25) |
| qt6-qtbase-devel | 6.6.2 |
| boost-json | 1.75.0 |

Removal: `sudo dnf history undo 167` (transaction 167, 2026-10-20 17:21, 31 packages, "Complete!").

## Installation layout

`~/anorman-fdp/{Fermi-Data-Platform-Tools,htgettoken,Fermi-SSO-AccessLib}`
(rsync of the Mac checkouts at 5003482 / badb68a / 5b11308, clean).

## Automated results (2026-10-21, run by Claude)

| # | Check | Result |
|---|---|---|
| B0 | Dependencies from AppStream/CRB/EPEL/OSG (dnf transaction 167) | pass |
| B1 | `./bootstrap.sh --with-qt --htgettoken-src ../htgettoken`: venv with system Python 3.9.25, htgettoken 2.6; configure `fdp 0.10.0: xrootd=ON openmp=ON cli=ON python=ON qt=ON tests=ON`; **0 compiler warnings** (gcc 11.5) | pass |
| B2 | ctest 4/4: fdp-unit-tests (CppUnit, 31), fdp-c-api-tests, fdp-cli-mock-tests, fdp-qt-tests | pass |
| B3 | pytest `tests/python`: 42 passed, 7 skipped (`--live`) | pass |
| B4 | Linkage: system libcurl 7.76, OpenSSL 3, Boost 1.75 (json, container), yaml-cpp 0.6, XrdCl 5.9.6, libgomp, libstdc++; no missing libraries for fdp-ls / fdp-qt; Qt xcb plugin deps resolved | pass |
| B5 | `fdp-diag`: config (xrootd yes), htgettoken, WebDAV 207, clock 0 s, MetaCat 4.1.4, AmSC data API ok | pass |
| B6 | Anonymous live: `fdp-stat --checksum` (adler32 be111976), `fdp-get` of 2 files, `fdp-get -R` of a 6-file directory (1.4 MB), adler32-verified | pass |
| B7 | Python 3.9.25 bindings: `fdptools` 0.10.0, `FDP().ls("/amsc/public")` | pass |
| B8 | `fdp-token which` (public anonymous; `/amsc/dune` "htgettoken would run"); `fdp-token get -r` rejected with the `--role`/`-R` message | pass |
| B9 | fdp-qt offscreen screenshot (`scratch/fdp-qt-al9.png`): live listing of `/amsc/public/aidascout`, token toolbar | pass |
| B10 | htgettoken unit tests | pass (30) |
| B11 | Fermi SSO library bootstrap + tests (system Python 3.9.25); `[kerberos]` extra (gssapi) | pass (252, 1 skipped) |

Compared with AlmaLinux 8 (conda-forge GCC 15.3, XRootD 5.8.4, Qt 6.9.2), this
run uses the distro toolchain and older libraries (GCC 11.5, Boost 1.75,
yaml-cpp 0.6, libcurl 7.76, Qt 6.6.2) and the OSG XRootD 5.9.6 client.

## Interactive checklist (0.10.0 syntax)

```sh
ssh -Y anorman@mu2e-mc1-worker-01.fnal.gov
source ~/anorman-fdp/env.sh
```

Each Command cell holds exactly one shell command line: copy only the text
inside the backticks.

| # | Test | Command | Expected | Result |
|---|---|---|---|---|
| J1 | Token via Kerberos | `fdp-token get --role duneread --no-browser` | token, ~3 h left | pass |
| J2 | Token with device login | `fdp-token get --role novaendwrite --headless` | cilogon device URL; token after approval | pass |
| J3 | Discovery of plain htgettoken output | `htgettoken -a htvaultprod.fnal.gov -i amsc -r novaendwrite --nooidc; fdp-token scan -v` | /tmp/bt_u<uid> as novaendwrite | pass |
| J4 | Token choice | `fdp-token which /amsc/novaend; fdp-token which -w /amsc/dune/scratch` | token, file, reason | pass |
| J5 | Private listing WebDAV | `fdp-ls -l /amsc/dune` | listing | pass |
| J6 | XRootD (XrdCl 5.9.6) | `fdp-ls --protocol xrootd /amsc/dune; fdp-get root://amsc.fnal.gov//amsc/public/cods-cl/dataset.17.20260820.json $FDP_TEST_ROOT/scratch/x/` | listing; file verified | pass |
| J7 | Upload / remove | `echo t > $FDP_TEST_ROOT/scratch/t.txt; fdp-put $FDP_TEST_ROOT/scratch/t.txt /amsc/dune/scratch/anorman/; fdp-stat --checksum /amsc/dune/scratch/anorman/t.txt; fdp-rm -f /amsc/dune/scratch/anorman/t.txt` | adler32 matches; removed | pass |
| J8 | Recursive round trip | `fdp-put -R $FDP_TEST_ROOT/scratch/dl/model /amsc/dune/scratch/anorman/al9; fdp-get -R /amsc/dune/scratch/anorman/al9 $FDP_TEST_ROOT/scratch/back; fdp-rm -Rf /amsc/dune/scratch/anorman/al9` | 6 files each way | pass |
| J9 | Live pytest | `FDP_LIVE_SCRATCH=/amsc/dune/scratch/anorman venv/bin/python -m pytest tests/python --live --bindir build` | live tests pass | pass |
| J10 | fdp-qt over X11 | `./start-fdp-qt.sh --remote /amsc/novaend` | window; role follows path; path tooltips | pass |
| J11 | fdp-qt Get token / Renew / transfer | toolbar; drag a file | dialog or renewed lifetime; verified transfer | pass |
| J12 | MetaCat | `fdp-meta login && fdp-meta query 'files from treasure:collide-1m limit 3'` | session; 3 `treasure:DYJetsToLL_...parquet` names | pass |
| J13 | Fermi SSO, password (changed from Kerberos at the tester's request) | `../Fermi-SSO-AccessLib/venv/bin/fermi-sso-probe -a password -u anorman -c $FDP_TEST_ROOT/sso.cookies -U "https://mu2e-shifts.fnal.gov/login/oidc?next=/"` | prompts for the password; exit 0; jar mode 600 | pass (SAML: DocDB; OIDC: mu2e-shifts) |

Notes on J13: the pasted command was split before the URL, so the probe ran
without one and used its default, the DocDB SAML entry point
(`mu2e-docdb.fnal.gov/cgi-bin/sso/DocumentDatabase`): password login
performed, two 303 redirects through pingprod, landed on DocDB with the
`mellon-sso_mu2e-docdb.fnal.gov` session cookie, "RESULT: login SUCCEEDED".
The `exit=127` printed after it belonged to the stray URL line.  The command
now passes the URL with `-U`, so a split line fails instead of falling back to
the default; with it, the OIDC site (mu2e-shifts) was reported passing by the
tester on 2026-10-21.

## Resume

Rebuild after an update: `source ~/anorman-fdp/env.sh && cmake --build build -j 16 && ctest --test-dir build`.
Removal: `rm -rf ~/anorman-fdp` and `sudo dnf history undo 167`.
