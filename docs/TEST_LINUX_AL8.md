# Linux test record: AlmaLinux 8.10 (novadaq-near-gateway-01)

Platform test of fdp-tools 0.9.1 (commit `530ba0f`) on a NOvA DAQ gateway,
without root, with htgettoken and the Fermi SSO library from local checkouts.
Automated results below were run by Claude on 2026-10-20; the interactive
checklist (I1-I14) was run by Andrew Norman on 2026-10-20: all pass.

## Host

| Item | Value |
|---|---|
| Host / account | `novadaq@novadaq-near-gateway-01.fnal.gov` (shared operations account, home on NFS `novadaq-near-dd-03:/data/home`) |
| OS | AlmaLinux 8.10, kernel 4.18.0-553, glibc 2.28, x86_64, 16 cores, 31 GB |
| System toolchain | gcc 8.5, Python 3.6.8, no cmake, no Boost/yaml-cpp/CppUnit/XRootD/Qt; no sudo |
| Network | conda.anaconda.org (conda-forge), pypi, github, amsc.fnal.gov:2880, htvaultprod reachable; **repo.anaconda.com blocked** |
| Kerberos | forwarded ticket `anorman@FNAL.GOV` |

## Installation layout (nothing outside `~/anorman-fdp`)

```
~/anorman-fdp/
  bin/micromamba                    micromamba 2.9.0 (user space)
  conda/envs/fdp/                   conda-forge env (2.7 GB)
  env.sh                            source this: activates env, PATH, PYTHONPATH, CC/CXX
  Fermi-Data-Platform-Tools/        rsync of the Mac working tree (530ba0f); venv/, build/
  htgettoken/                       rsync of ../htgettoken (badb68a), installed into the FDP venv
  Fermi-SSO-AccessLib/              rsync of ../Fermi-SSO-AccessLib (5b11308, 0.3.0); own venv/
  scratch/                          download targets, screenshots
  create.log bootstrap.log sso-bootstrap.log
```

No changes to `~/.bashrc`, `~/.condarc` or system packages.  Removal:
`rm -rf ~/anorman-fdp` (and any token files listed by `fdp-token scan`).

conda-forge environment (`--override-channels -c conda-forge`, `--no-rc`):

| Package | Version |
|---|---|
| gcc / g++ | 15.3.0 (conda-forge; `CC`/`CXX` set by env.sh, system gcc 8.5 not used) |
| cmake | 4.2.3 |
| python | 3.9.23 (venv for fdptools, htgettoken, pytest) |
| libboost-devel | 1.90.0 |
| xrootd | 5.8.4 (the Mac build uses XRootD 6) |
| qt6-main | 6.9.2, plus libgl-devel / libegl-devel / libopengl-devel (needed by Qt6Gui's WrapOpenGL) |
| libcurl / openssl | 8.18.0 / 3.6.5 |
| yaml-cpp / cppunit / pybind11 | 0.8.0 / 1.15.1 / 3.1.0 |
| htgettoken | 2.6 (from the checkout, with gssapi built against conda krb5) |

Reproduce:

```sh
mkdir -p ~/anorman-fdp/bin && cd ~/anorman-fdp
curl -sL https://micro.mamba.pm/api/micromamba/linux-64/latest | tar -xj -C . bin/micromamba
export MAMBA_ROOT_PREFIX=$PWD/conda
bin/micromamba create --no-rc --override-channels -c conda-forge -y -n fdp python=3.9 pip cmake make \
    pkg-config c-compiler cxx-compiler "libboost-devel>=1.75" yaml-cpp cppunit pybind11 libcurl openssl \
    xrootd qt6-main krb5 pytest libgl-devel libegl-devel libopengl-devel
source ~/anorman-fdp/env.sh
PYTHON=$CONDA_PREFIX/bin/python3.9 ./bootstrap.sh --fresh --htgettoken-src ../htgettoken --qt-prefix $CONDA_PREFIX
```

## Automated results (2026-10-20)

| # | Check | Result |
|---|---|---|
| A1 | Configure: `fdp 0.9.1: xrootd=ON openmp=ON cli=ON python=ON qt=ON tests=ON` | pass |
| A2 | Build: libfdp, 11 `fdp-*` tools, fdp-qt, fdptools; **0 compiler warnings** (gcc 15.3) | pass |
| A3 | Linkage: libfdp needs only system glibc libraries (pthread, m, c, dl, rt, resolv) besides the env; no "not found" for fdp-ls / fdp-qt; Qt xcb plugin deps resolved | pass |
| A4 | ctest 4/4: fdp-unit-tests (CppUnit, 31), fdp-c-api-tests, fdp-cli-mock-tests (pytest, Python 3.9), fdp-qt-tests (QtTest offscreen) | pass |
| A5 | `pytest tests/python --bindir build`: 41 passed, 7 skipped (the `--live` tests) | pass |
| A6 | `fdp-diag`: config (xrootd support yes), htgettoken found, WebDAV 207, clock skew 0 s, MetaCat 4.1.4, AmSC data API ok; xrootd and tokens skipped (no token) | pass |
| A7 | Live WebDAV anonymous: `fdp-ls -l /amsc/public/treasure/aoj/data`, `fdp-stat --checksum` (adler32 be111976), `fdp-ls --json` | pass |
| A8 | Live downloads: 2 files (2.9 KB), `fdp-get -r` of a directory (6 files, 1.4 MB), Python `FDP().get`; all adler32-verified | pass |
| A9 | Python 3.9 bindings: `import fdptools` (0.9.1), `FDP().ls("/amsc/public")` | pass |
| A10 | `fdp-token which` / `scan` without tokens: public read anonymous, `/amsc/dune` "htgettoken would run", "no tokens found" | pass |
| A11 | fdp-qt offscreen screenshot (`scratch/fdp-qt-linux.png`): live listing of `/amsc/public/aidascout`, token toolbar (Get token / Renew / Rescan) | pass |
| A12 | htgettoken unit tests (`tests/unit`, Python 3.9) | pass (30) |
| A13 | Fermi SSO library `bootstrap.sh` (Python 3.9 venv) test suite | pass (252, 1 skipped) |
| A14 | Fermi SSO `[kerberos]` extra (gssapi) installs; `fermi-sso-probe`, `fermi-sso-cookies` run | pass |
| A15 | htgettoken live regression tests (`tests/0xx-*`) | not run: they obtain vault credentials in the shared account |
| A16 | Any operation needing a bearer token (XRootD, private paths, uploads, MetaCat login) | pass (interactive, I1-I14) |

Notes:
- `CMAKE_HAVE_LIBC_PTHREAD - Failed` in the configure log is expected with the
  conda glibc 2.17 sysroot (threads come from `-pthread`).
- `known_hosts` on the Mac has a stale key for 131.225.198.40 (line 27); the
  host-name key matches.  `ssh-keygen -R 131.225.198.40` removes the warning.

## Re-runs

| # | Date | Version | Check | Result |
|---|---|---|---|---|
| R1 | 2026-10-20 | 0.10.0 (`-r` removed, D36; tree synced from the Mac, uncommitted) | rebuild: 0 compiler warnings; ctest 4/4; `fdp-ls --version` 0.10.0; `fdp-token get -r duneread` exits 2 with the `--role` / `-R` message | pass |
| R2 | 2026-10-21 | 0.10.0 | interactive spot check with the new syntax (run by Claude, private `FDP_TOKEN_DIR`): `fdp-token get --role duneread --no-browser`; `fdp-token get --role dunewrite --no-browser` (needed `~/.config/htgettoken/credkey-amsc-dunewrite` = `anorman`, as htgettoken writes after an OIDC login; added for the test and removed after); `fdp-get -R` public dir (6 files); `fdp-put -R` / `fdp-ls -R` / `fdp-get -R` round trip in `/amsc/dune/scratch/anorman/r2-111457`, adler32-verified both ways; `fdp-rm -Rf` then `fdp-ls` exit 5; `fdp-rm -rf` rejected. Cleanup: bearer tokens, the added credkey, `/tmp/vt_u46550` (left from I-tests) removed | pass |

## Security notes for interactive testing

`novadaq` is a shared account: anyone who can log in as novadaq can read files
it owns, including bearer tokens (`/tmp/bt_u<uid>`, `$TMPDIR/fdp_bt_*`) and the
**vault token** htgettoken stores (`/tmp/vt_u<uid>`, valid about a week), which
can mint new bearer tokens with your identity.  Suggested:

```sh
export FDP_TOKEN_DIR=$FDP_TEST_ROOT/tokens; mkdir -p -m 700 $FDP_TOKEN_DIR   # bearer tokens kept here
# ... tests ...
fdp-token scan; rm -f $FDP_TOKEN_DIR/* /tmp/bt_u$(id -u) /tmp/vt_u$(id -u)   # afterwards
```

## Interactive test checklist

Commands as run against 0.9.1 (`530ba0f`).  From 0.10.0 the role option is
`--role` only and `-r` is rejected (D36): read `fdp-token get -r ROLE` as
`fdp-token get --role ROLE`.

Login with X11 forwarding (XQuartz on the Mac):

```sh
ssh -Y novadaq@novadaq-near-gateway-01.fnal.gov
source ~/anorman-fdp/env.sh
```

| # | Test | Command | Expected | Result |
|---|---|---|---|---|
| I1 | Token via Kerberos (no browser) | `fdp-token get -r duneread --no-browser` | token, ~3 h left | pass |
| I2 | Token with device login | `fdp-token get -r novaendwrite --headless` | prints cilogon device URL; token after approval | pass |
| I3 | Discovery of plain htgettoken output | `htgettoken -a htvaultprod.fnal.gov -i amsc -r novaendwrite --nooidc; env -u FDP_TOKEN_DIR fdp-token scan -v` (a set `token.dir` confines the scan) | /tmp/bt_u<uid> listed as novaendwrite with storage scopes | pass |
| I4 | Token choice | `fdp-token which /amsc/novaend; fdp-token which -w /amsc/dune/scratch` | names token, file, reason | pass |
| I5 | Private listing WebDAV | `fdp-ls -l /amsc/dune` | listing | pass |
| I6 | XRootD (XrdCl 5.8) | `fdp-ls --protocol xrootd /amsc/dune; fdp-get root://amsc.fnal.gov//amsc/public/cods-cl/dataset.17.20260820.json $FDP_TEST_ROOT/scratch/x/` | listing; file verified | pass |
| I7 | Upload / remove | `echo t > $FDP_TEST_ROOT/scratch/t.txt; fdp-put $FDP_TEST_ROOT/scratch/t.txt /amsc/dune/scratch/anorman/; fdp-stat --checksum /amsc/dune/scratch/anorman/t.txt; fdp-rm -f /amsc/dune/scratch/anorman/t.txt` | adler32 matches; removed | pass |
| I8 | Live pytest | `FDP_LIVE_SCRATCH=/amsc/dune/scratch/anorman venv/bin/python -m pytest tests/python --live --bindir build` | live tests pass with cached tokens | pass |
| I9 | fdp-qt over X11 | `./start-fdp-qt.sh --remote /amsc/novaend` | window; role follows path; path tooltips name the token | pass |
| I10 | fdp-qt Get token / Renew | toolbar buttons | device-URL dialog or renewed lifetime | pass |
| I11 | fdp-qt transfer | drag a public file to the local pane | progress, verified | pass |
| I12 | MetaCat | `fdp-meta login && fdp-meta query 'files from <ns>:<ds> limit 3'` | session, results | pass |
| I13 | Fermi SSO, Kerberos | `Fermi-SSO-AccessLib/venv/bin/fermi-sso-probe -a kerberos -c $FDP_TEST_ROOT/sso.cookies -q URL` | exit 0 | pass |
| I14 | Cleanup | see security notes | no tokens left | pass |
