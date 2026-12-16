# CLAUDE.md - Fermi Data Platform Tools

## 1. Project Overview

Tools for the Fermi Data Platform (FDP): a C++17 library **libfdp** (with a C ABI
and pybind11 bindings `fdptools`) and the `fdp-*` command-line tools for listing,
downloading and uploading files (relative paths resolve against a remote
working directory kept by `fdp-cd` / `fdp-pwd`) on the FDP dCache (`amsc.fnal.gov`, WebDAV port
2880 and XRootD), third-party copy, MetaCat / AmSC catalog metadata
(generate, validate, declare, query) and Globus transfers through the AmSC data
movement API. The GUIs (fdp-qt, FDP Browser) and the macOS packages are in the separate repository
`normanajn/Fermi-Data-Platform-GUI`, which pins this one as a submodule (D56).  Bearer tokens come from
`htgettoken` (vault `htvaultprod.fnal.gov`, issuer `amsc` or per project
`roles.<p>.issuer`), one cached token per (issuer, role), written `ISSUER:ROLE`.  Status: `docs/STATUS.md`; decisions: `docs/DECISIONS.md`.

## 2. Setup and Running

```sh
./bootstrap.sh --install-deps                 # brew/dnf/apt deps, venv/, build/, ctest
source venv/bin/activate                      # htgettoken on PATH
build/fdp-diag                                # endpoints, htgettoken, tokens
build/fdp-ls -l /amsc/public/treasure/aoj/data
build/fdp-tree -L 2 /amsc/public                 # tree view (Client::walk, level-parallel)
build/fdp-cd /amsc/dune/scratch/$USER && build/fdp-pwd   # relative paths now resolve there
build/fdp-token get --role duneread               # browser login the first time
build/fdp-get -R /amsc/public/treasure/aoj ./aoj
build/fdp-put -R ./results /amsc/dune/scratch/$USER/     # dunewrite
build/fdp-cp results.h5 /amsc/nova/scratch/$USER/r.h5     # cp rules: DEST required
build/fdp-meta generate --data-directory /amsc/dune/scratch/$USER/results --namespace dune_x --dataset r1 -o m.json
build/fdp-meta login && build/fdp-meta declare --namespace dune_x --dataset r1 --metadatafile m.json
PYTHONPATH=build/python venv/bin/python -c 'import fdptools; print(fdptools.FDP().ls("/amsc"))'
```

Windows 11: `powershell -ExecutionPolicy Bypass -File bootstrap.ps1 -InstallDeps`.

## 3. Architecture

- `src/include/fdp/` public headers; `src/cpp/core` (config, http/libcurl, token
  manager running htgettoken, JSON, diagnostics, C ABI), `src/cpp/storage`
  (WebDAV via libcurl + Boost.PropertyTree, XRootD via XrdCl, TPC),
  `src/cpp/meta` (MetaCat REST, AmSC helpers), `src/cpp/globus`,
  `src/cpp/cli` (one executable per tool, Boost.Program_options; fdp-put and
  fdp-cp share `upload_main` in common_cli),
  `python/bindings.cpp` + `src/fdptools` (Python).
- Relative remote paths resolve against `storage.cwd` (`Location::parse`),
  default `storage.base_path`.  The CLIs fill it from the fdp-cd state file
  `~/.config/fdp/cwd[.$FDP_SESSION]` (common_cli.cpp), ranked below
  `FDP_STORAGE_CWD` and `--cwd`; GUIs and Python do not read that file.
- Shell completion: `completions/zsh/_fdp`, `completions/bash/fdp` call the
  hidden `TOOL --complete-options` (common_cli `parse`) and `fdp-ls
  --complete=PREFIX | --complete-roles | --complete-keys` (no htgettoken,
  2 s/4 s timeouts, 30 s listing cache in `$XDG_RUNTIME_DIR/fdp-complete-u<uid>`).
- Client::get/put plan the file list, then transfer files in parallel with
  OpenMP; each backend call fetches the role token it needs (TokenManager is
  thread-safe; htgettoken runs serialised).  Public WebDAV reads go without a
  token; XRootD always sends one (ztn plugin via `BEARER_TOKEN_FILE`,
  one channel per role).
- Downloads go to `*.fdp-part`, are adler32-verified, then renamed.  Uploads send
  `Digest: adler32=` and compare with PROPFIND `Checksums`.  dCache never
  overwrites: `--replace` deletes first.
- The public headers and the C ABI are consumed by the GUI repository: after an API
  change, update its `extern/fdp-tools` submodule and build it.

## 4. Configuration Schema

`config/fdp.yaml` (searched: `--config`, `$FDP_CONFIG`, `./config/fdp.yaml`,
`~/.config/fdp/fdp.yaml`).  Precedence: command line > `FDP_*` env > `.env` > YAML
> defaults; env name = `FDP_` + key upper-cased with `.`→`_`.

```yaml
endpoints: {webdav: https://amsc.fnal.gov:2880, xrootd: root://amsc.fnal.gov,
            metacat: https://metacat.fnal.gov:9443/amsc_meta_prod/app,
            metacat_auth: https://metacat.fnal.gov:8143/auth/amsc,
            amsc_data_api: https://amsc-data-api.nersc.gov}
storage: {base_path: /amsc, public_path: /amsc/public, default_protocol: webdav,
          cwd: ""}           # relative-path base; "" = base_path; fdp-cd state file outranks it
token: {vault: htvaultprod.fnal.gov, issuer: amsc, htgettoken: htgettoken, min_lifetime: 300, honor_env: true}
roles:                       # /amsc/<project> -> roles; unlisted: <project>read/<project>write
                             # issuer: htgettoken -i of the roles ("" = token.issuer); amsc:novaread != nova:novaread
  dune: {read: duneread, write: dunewrite}
  nova: {read: novaread, write: novawrite, issuer: amsc}
  amsc: {read: amscana, write: amscana}
metacat: {username: "", token_file: ""}
globus: {client_id: 57554043-6dd8-410b-8ece-cd54e9c003bb, resource_server: 08da012c-6998-46f9-9375-a6985ebe3f2b,
         collections: {fdp_public: 73edb319-d876-4143-b5fc-5a47c61b0c02}}
transfer: {parallel: 4, retries: 3, timeout: 600, verify_checksum: true}
```

## 5. Testing

```sh
ctest --test-dir build --output-on-failure        # CppUnit, C ABI, pytest (mock dCache/MetaCat)
venv/bin/python -m pytest tests/python --bindir build
venv/bin/python -m pytest tests/python --live --bindir build    # production FDP; auth tests need cached tokens
python3 tests/python/mock_dcache.py --port 8080 --root /tmp/mockroot   # standalone mock server
```

Results and platform coverage: `docs/TEST_MATRIX.md`.
