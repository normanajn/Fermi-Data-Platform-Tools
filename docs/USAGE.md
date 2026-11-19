# Using the Fermi Data Platform tools

This guide is organised by task. Every example is a complete command line.
Man pages: `fdp-completion(7)`, `fdp-cd(1)`, `fdp-pwd(1)`, `fdp-ls(1)`, `fdp-tree(1)`, `fdp-get(1)`, `fdp-put(1)`, `fdp-cp(1)`, `fdp-rm(1)`, `fdp-mkdir(1)`,
`fdp-stat(1)`, `fdp-tpc(1)`, `fdp-meta(1)`, `fdp-token(1)`, `fdp-diag(1)`,
`libfdp(3)`, `fdp_c(3)`, `fdptools(3)`. Read them in place with:

```sh
MANPATH="$PWD/man:$MANPATH" man fdp-get
```

The examples assume the tools are on `PATH` (`build/` after a build, or the
install prefix). The FDP documentation is at
<https://fnal-scd.github.io/fdpdocs/>.

## 1. Paths, roles and configuration in one page

* Remote paths can be absolute (`/amsc/dune/scratch/x`), relative to the
  remote working directory (`dune/scratch/x`, `../x`), or URLs:
  `https://amsc.fnal.gov:2880/amsc/...`, `davs://...`,
  `root://amsc.fnal.gov//amsc/...`.  The working directory is `/amsc` until
  changed with `fdp-cd` (section 3a).
* `/amsc/public/...` is world-readable. Reads there over WebDAV go out **without**
  a token.
* For everything else the project is the first component under `/amsc`.
  The project's read role is used for reads and its write role for writes:

  | project | read role | write role |
  |---------|-----------|------------|
  | dune    | duneread  | dunewrite  |
  | mu2e    | mu2eread  | mu2ewrite  |
  | nova    | novaread  | novawrite  |
  | amsc    | amscana   | amscana    |
  | other `X` | `Xread` | `Xwrite`   |

* `--role ROLE` forces a role in every tool; it has no short form.  Recursion is
  `-R` / `--recursive` (`fdp-ls`, `fdp-get`, `fdp-put`, `fdp-rm`).  `-r` is not
  an option anywhere: until 0.9.1 it meant `--role` in some tools and
  `--recursive` in others, and it is now rejected with a message naming both.
* Configuration precedence is: command line > `FDP_*` environment > `.env` >
  `config/fdp.yaml` (or `~/.config/fdp/fdp.yaml`) > defaults. The environment
  name of a key is `FDP_` + the key upper-cased, with `.` → `_`. For example
  `transfer.parallel` → `FDP_TRANSFER_PARALLEL` and `roles.icarus.write` →
  `FDP_ROLES_ICARUS_WRITE`.

```sh
fdp-diag --show-config                                   # effective configuration
fdp-ls --set roles.icarus.read=icarusana /amsc/icarus    # one-off override
export FDP_TRANSFER_PARALLEL=8                           # session override
```

## 2. Tokens

Tokens come from `htgettoken` (vault `htvaultprod.fnal.gov`, issuer `amsc`
unless a project's `roles.<project>.issuer` names another).
A token is identified by issuer and role, written `ISSUER:ROLE`: the FDP role
`amsc:novaread` and a `novaread` role of another issuer (`nova:novaread`) are
different tokens.  `--role` accepts either form; a bare role takes the issuer
the roles map lists it under.
Each (issuer, role) is cached in its own file, `fdp_bt_u<uid>_<issuer>_<role>`, in
`$XDG_RUNTIME_DIR` or the temporary directory. The tools fetch tokens on
demand. To get them in advance (the first time opens a browser login):

```sh
fdp-token get --role duneread
fdp-token get --role dunewrite
fdp-token get --role amscana
```

Over ssh, or anywhere without a local browser:

```sh
fdp-token get --role dunewrite --headless       # prints the URL and code to open elsewhere
```

Inspect and manage tokens:

```sh
fdp-token list                              # roles map and token state
fdp-token show --role duneread                  # subject, expiry, scopes, groups
fdp-token get --for /amsc/dune/scratch -w   # role picked from the path (dunewrite)
fdp-token destroy --role dunewrite
```

Use a cached token with other tools:

```sh
eval $(fdp-token env --role duneread)
gfal-ls https://amsc.fnal.gov:2880/amsc/dune
curl -H "Authorization: Bearer $(fdp-token show --role duneread --raw)" https://amsc.fnal.gov:2880/amsc/dune/
```

If `$BEARER_TOKEN` or `$BEARER_TOKEN_FILE` is set, it is used instead of the
role tokens, unless a role is forced with `--role`. To ignore them, set
`--set token.honor_env=false`. To use one specific token file for everything:
`--token-file FILE`.

## 3. Listing and inspecting

```sh
fdp-ls                                           # the working directory (fdp-pwd)
fdp-ls -lH /amsc/public/treasure/aoj/data        # long, human sizes
fdp-ls -R /amsc/public/treasure/aoj              # recursive
fdp-ls --json /amsc/dune/scratch                 # JSON (duneread)
fdp-stat /amsc/public/treasure/aoj/data/RunG_batch0.h5
```

`fdp-stat` prints the size, the modification time, the dCache adler32, and the
https and root URLs.

### Tree view (fdp-tree)

```sh
fdp-tree                                         # the working directory, whole tree
fdp-tree -L 2 /amsc/public                       # two levels only (stops the PROPFINDs)
fdp-tree -d --charset ascii /amsc/nova           # directories only, ASCII lines (novaread)
fdp-tree -H --du -D --dirsfirst /amsc/public/fdptest   # sizes, directory totals, dates
fdp-tree --json --du /amsc/mu2e | jq .du         # nested JSON
```

```
/amsc/public/treasure/aoj/
└── data/
    ├── RunG_batch0.h5
    ...
    └── RunH_batch9.h5

1 directory, 80 files
```

Each level's directories are listed in parallel (`transfer.parallel` threads).
Names starting with `.` are hidden unless `-a`.  A subdirectory that cannot be
listed is shown as `[error opening dir: ...]` and the exit status is 12.  With
`-L`, `--du` shows `-` for directories at the limit (not listed) and `N+` for
directories whose total is only a lower bound.

## 3a. Remote working directory (fdp-cd, fdp-pwd)

`fdp-cd` sets the directory against which every `fdp-*` tool resolves relative
remote paths; `fdp-pwd` prints it.  Absolute paths and URLs are unaffected.

```sh
fdp-cd /amsc/dune/scratch/$USER        # checked on the server (duneread): must be a directory
fdp-pwd                                # /amsc/dune/scratch/anorman
fdp-ls -l                              # lists it
fdp-put results.h5                     # -> /amsc/dune/scratch/anorman/results.h5 (DEST defaults to it)
fdp-put -R ./run42 run42               # -> .../anorman/run42
fdp-cd run42 && fdp-get file1.h5       # -> ./file1.h5 (local DEST defaults to .)
fdp-cd ..                              # relative to the current one
fdp-cd -                               # previous directory (printed)
fdp-cd                                 # back to /amsc
fdp-cd --no-check /amsc/dune/scratch/$USER/later   # not created yet
fdp-pwd --url                          # https://amsc.fnal.gov:2880/amsc/dune/scratch/anorman
```

Where it is kept and what wins:

| source (highest first) | example |
|---|---|
| `--cwd DIR` or `--set storage.cwd=DIR` on any tool | `fdp-ls --cwd /amsc/public` |
| `FDP_STORAGE_CWD` | `FDP_STORAGE_CWD=/amsc/public fdp-ls` |
| `fdp-cd` state file `~/.config/fdp/cwd` (`cwd.$FDP_SESSION` if set) | `fdp-cd /amsc/dune` |
| `storage.cwd` in `.env` / `fdp.yaml` | `storage: {cwd: /amsc/dune}` |
| `storage.base_path` | `/amsc` |

The state file is per user and shared by all shells, like a bookmark.  For a
separate working directory per shell (closer to the shell's own `cd`), add
`export FDP_SESSION=$$` to `~/.zshrc` / `~/.bashrc`.  `fdp-pwd -v` (or
`--json`) names the source in effect.  The GUIs (fdp-qt, FDP Browser) and the
Python `fdptools.FDP()` do not read the state file; they use `storage.cwd`
from the configuration or `FDP_STORAGE_CWD` only.

## 3b. Shell completion

TAB completes options and their values, subcommands, local files, and remote
paths, listed from the server (absolute, relative to `fdp-pwd`, or URLs):

```sh
fdp-cd /amsc/public/tr<TAB>          # -> /amsc/public/treasure/
fdp-get ao<TAB>                      # aoj/  aoj_tokenized_Feb2026/
fdp-put res<TAB> scr<TAB>            # local results.h5, then remote scratch/
fdp-ls --protocol <TAB>              # webdav xrootd
fdp-token get --role dune<TAB>       # duneread dunewrite
```

Completion never runs htgettoken: a protected directory completes once a
token for it is cached.  Listings are cached for 30 s (`FDP_COMPLETE_TTL`).
How to enable it in zsh and bash: [COMPLETION.md](COMPLETION.md) and
`fdp-completion(7)`.

## 4. Downloading

```sh
fdp-get /amsc/public/treasure/aoj/data/RunG_batch0.h5 .
fdp-get /amsc/public/amsc.txt /tmp/amsc.txt
fdp-get -R -j 8 /amsc/public/treasure/aoj/data ./aoj-data   # recursive, 8 parallel
fdp-get -Rn /amsc/public/treasure/aoj ./aoj                  # dry run: show the plan
fdp-get --skip-existing -R /amsc/dune/scratch/run42 ./       # only missing files
fdp-get -f /amsc/public/amsc.txt ./                          # overwrite local copy
fdp-get --resume /amsc/public/treasure/aoj/data/RunG_batch1.h5 ./RunG_batch1.h5
```

How a download proceeds:

1. Data is written to `DEST.fdp-part`.
2. The adler32 of the received data is compared with the value dCache reports.
3. On a match the file is renamed to `DEST`.
4. On a mismatch the partial file is deleted and the exit status is 9.

`--no-verify` skips the comparison.

## 5. Uploading

```sh
fdp-put results.h5 /amsc/dune/scratch/anorman/              # dunewrite
fdp-put -R -j 8 ./run42 /amsc/dune/scratch/anorman/         # tree -> .../anorman/run42
fdp-put -R --skip-existing ./run42 /amsc/dune/scratch/anorman/
fdp-put --replace results.h5 /amsc/dune/scratch/anorman/results.h5
fdp-put -n -R ./run42 /amsc/dune/scratch/anorman/           # dry run
fdp-put --role amscana notes.txt /amsc/amsc/notes/
```

dCache never overwrites a file. `fdp-put` checks for an existing file first
and exits with status 6, unless one of these options is given:

* `--replace`: delete the remote file, then upload.
* `--skip-existing`: leave the remote file alone.

Missing remote directories are created; `--no-mkdir` disables that. The local
adler32 is sent with the upload, and the size and checksum are checked again
afterwards.

`fdp-cp` is the same upload with `cp(1)` argument rules: the destination is
always the last argument and is required (`fdp-cp file` is a usage error,
whereas `fdp-put file` uploads into the `fdp-cd` directory).  Prefer it in
scripts.

```sh
fdp-cp run42.art /amsc/mu2e/scratch/anorman/run42_v2.art   # one file, new name (mu2ewrite)
fdp-cp a.h5 b.h5 /amsc/nova/scratch/anorman/batch1/        # into a directory (created)
fdp-cp -R -j 8 ./results /amsc/nova/scratch/anorman/        # tree -> .../anorman/results
```

## 6. Directories and removal

```sh
fdp-mkdir -p /amsc/dune/scratch/anorman/run43/raw
fdp-rm /amsc/dune/scratch/anorman/results.h5           # asks for confirmation
fdp-rm -Rn /amsc/dune/scratch/anorman/run42            # what would go
fdp-rm -Rf /amsc/dune/scratch/anorman/run42            # no prompt
```

## 7. Third-party copy (server to server)

`fdp-tpc` copies directly between another WebDAV storage and FDP. The data
does not pass through the client.

* **Pull (default):** FDP fetches from the source.
* **Push:** the source sends to FDP.

Tokens:

* FDP side: from the roles map.
* Other side: from `htgettoken -i <issuer>`. The issuer defaults to the FDP
  project, e.g. `dune`.

```sh
fdp-tpc https://fndcadoor.fnal.gov:2880/pnfs/fnal.gov/usr/dune/persistent/f.root \
        /amsc/dune/scratch/anorman/f.root
fdp-tpc -m push --other-issuer dune \
        https://fndcadoor.fnal.gov:2880/pnfs/fnal.gov/usr/dune/persistent/f.root \
        /amsc/dune/scratch/anorman/f.root
```

## 8. Metadata (MetaCat / AmSC catalog)

Reads are anonymous:

```sh
fdp-meta version
fdp-meta namespaces
fdp-meta datasets 'treasure'
fdp-meta files treasure:aoj
fdp-meta show treasure:RunG_batch0.h5
fdp-meta find /amsc/public/treasure/aoj/data/RunG_batch0.h5
fdp-meta query "files from treasure:aoj limit 5"
fdp-meta query --with-metadata "files where name = 'RunG_batch0.h5'"
```

Declaring a dataset has four steps: generate, check, log in, declare.

1. **Generate** the declaration JSON. This is the equivalent of the FDP
   example scripts `generate_metadata.py` and `generate_metadata_remote.py`.

   ```sh
   # files already on FDP: listed over WebDAV, sha256 computed by streaming
   fdp-meta generate --data-directory /amsc/dune/scratch/anorman/run42 \
       --namespace dune_fdp --dataset run42 --extension .h5 -o run42.json

   # local copy of a directory that is (or will be) /amsc/dune/scratch/anorman/run42
   fdp-meta generate --data-directory ./run42 --remote-path /amsc/dune/scratch/anorman/run42 \
       --namespace dune_fdp --dataset run42 --nsubdirs 1 -o run42.json
   ```

   Rules for MetaCat names:

   * Names must be unique within a namespace. `--nsubdirs N` prefixes the last
     N directories.
   * Names may only contain `a-z A-Z 0-9 - . _ /`. Without
     `--ignore-bad-files` or `--fix-bad-files`, an invalid name aborts and
     nothing is written.

2. **Check** the JSON against the MetaCat and AmSC rules:

   ```sh
   fdp-meta validate --namespace dune_fdp --metadatafile run42.json
   ```

3. **Log in** (the session is stored in `~/.config/fdp/metacat_token`, mode 600):

   ```sh
   fdp-meta login
   fdp-meta whoami
   ```

4. **Declare.** This creates the namespace and dataset if they are missing:

   ```sh
   fdp-meta declare --namespace dune_fdp --dataset run42 --metadatafile run42.json \
       --owner-role dune_write --dataset-description "DUNE run 42 test sample"
   fdp-meta declare -n --namespace dune_fdp --dataset run42 --metadatafile run42.json   # validate only
   ```

Update metadata of declared files from a JSON array of
`{"namespace": ..., "name": ..., "metadata": {...}}`:

```sh
fdp-meta update --inputfile updates.json                       # merge
fdp-meta update --inputfile updates.json --update-mode replace
```

Required AmSC fields:

* Files and datasets both need `AmSC.common.type`, `AmSC.common.description`
  and `AmSC.common.location`.
* The type is `artifact` for files and `scientificWork` for datasets.
* `AmSC.common.display_name` is optional.

A namespace whose name contains **"test"** is never migrated to the AmSC
catalog. `validate` warns about this.

## 9. Python

```python
import fdptools

fdp = fdptools.FDP()                         # same configuration rules as the CLIs
for e in fdp.ls("/amsc/public/treasure/aoj/data")[:5]:
    print(e.name, fdptools.human_size(e.size), e.checksums.get("adler32"))

entries, errors = fdp.walk("/amsc/public/treasure", max_depth=2)   # pre-order; errors: {dir: msg}

r = fdp.get("/amsc/public/amsc.txt", "/tmp/",
            progress=lambda p: print(f"{p.bytes_done}/{p.bytes_total}") or True)
print(r.done, r.failed, r.items[0].checksum)

fdp.put(["results.h5"], "/amsc/dune/scratch/anorman/", parallel=4)    # dunewrite

rec = fdp.metacat.find_by_path("/amsc/public/treasure/aoj/data/RunG_batch0.h5")
print(rec[0]["metadata"]["AmSC.common.description"])

gen = fdp.metacat.generate("/amsc/dune/scratch/anorman/run42", "dune_fdp", "run42", remote=True)
problems = fdp.metacat.validate("dune_fdp", gen["files"])
```

Errors raise `fdptools.FDPError(message, code, code_name, http_status)`.
`fdptools.error_code(exc)` returns the numeric code.

## 10. Diagnostics

```sh
fdp-diag                                   # endpoints, htgettoken, clock, cached tokens
fdp-diag /amsc/dune/scratch/anorman        # + roles for that path and scope coverage
fdp-diag --json
```

`fdp-diag` never starts a login.

For offline experiments, run the mock server; `mock_dcache(1)` describes the
environment variables that point the tools at it:

```sh
python3 tests/python/mock_dcache.py --root /tmp/mock --port 8080
```

## 11. Troubleshooting

**`[3010] Authentication required` over XRootD**
: The FDP xrootd door rejects anonymous requests, even for `/amsc/public`.
  libfdp therefore always sends a token over XRootD, through the `ztn`
  security plugin (`$BEARER_TOKEN_FILE`). It uses the project's read role, or `amscana` when the path names
  no project. Get that token first, or use WebDAV, the default:

  ```sh
  fdp-token get --role amscana && fdp-ls --protocol xrootd /amsc/public
  ```

**`htgettoken not found (token.htgettoken = 'htgettoken')`**
: htgettoken is not on `PATH`. Any one of these fixes it:

  * activate the project venv; libfdp also tries `$VIRTUAL_ENV/bin/htgettoken`;
  * set the path in `~/.config/fdp/fdp.yaml` (`token: {htgettoken: /path/to/htgettoken}`);
  * export `FDP_TOKEN_HTGETTOKEN=/path/to/htgettoken`.

**`htgettoken failed ... an interactive login may be required`**
: The vault has no refresh token for this role yet, and a browser login was
  not allowed (`--no-browser`, a GUI, or no terminal). Run
  `fdp-token get --role ROLE` once in a terminal, or add `--headless` to do it
  from another machine.

**Upload fails with "remote file exists" / dCache "Operation not permitted"**
: dCache does not overwrite files. Use `--replace` (delete, then upload) or
  `--skip-existing`.

**HTTP 401/403 on a project path (exit 4)**
: The token's scopes or groups do not cover the path. Check with
  `fdp-diag /amsc/<project>/...` and `fdp-token show --role ROLE`. Request the
  affiliation role through ServiceNow; see the FDP "Getting Started" page.

**adler32 mismatch (exit 9)**
: The download was corrupted, or the file changed on the server. The partial
  file has already been removed; repeat the download.

**Metadata does not appear in the AmSC catalog**
: The namespace name contains "test", or a required `AmSC.common.*` field is
  missing. Run `fdp-meta validate`.

**Clock skew warnings**
: Token validity checks depend on the local clock. Run `fdp-diag`; a `warn`
  on `clock` means the skew is more than 60 s.

## Exit statuses (all tools)

| code | meaning |
|------|---------|
| 0 | success |
| 1 | generic error |
| 2 | usage |
| 3 | configuration |
| 4 | authentication |
| 5 | not found |
| 6 | exists |
| 7 | network |
| 8 | server |
| 9 | checksum |
| 10 | cancelled |
| 11 | unsupported |
| 12 | partial (some items failed) |

## 12. Globus / AmSC data movement API

`fdp-globus` submits Globus transfers through the AmSC data movement API
(`https://amsc-data-api.nersc.gov`, currently a demo instance). It uses a
Globus login, not a vault token. The defaults are the AmSC public client
(`globus.client_id`) and resource server (`globus.resource_server`) from
`generate_token.py`.

```sh
# one-time login: consent to data_access on the collections you will use;
# --domain forces an identity from that domain (NERSC accounts)
fdp-globus login -C fdp_public -C nersc --domain nersc.gov
fdp-globus whoami

# configured collection names (globus.collections.*)
fdp-globus collections

# copy the AOJ dataset to NERSC scratch, wait for completion
fdp-globus submit --label "AOJ to NERSC" --wait \
    fdp_public:/amsc/public/treasure/aoj/ nersc:/pscratch/sd/a/anorman/

# later
fdp-globus status 6ec65387-2322-11f1-927c-02ea150f82e1
fdp-globus cancel 6ec65387-2322-11f1-927c-02ea150f82e1
```

Endpoints are `NAME:/path` (configured name), `UUID:/path` or
`globus://UUID/path`. Add collections with
`--set globus.collections.mysite=<uuid>` or in `config/fdp.yaml`.

The token is stored in `~/.config/fdp/globus_tokens.json` (mode 600) and
refreshed automatically. `GLOBUS_ACCESS_TOKEN` overrides it. To use the API
directly:

```sh
curl -H "Authorization: $(fdp-globus token)" \
     https://amsc-data-api.nersc.gov/transfer/globus/6ec65387-2322-11f1-927c-02ea150f82e1
```

The dCache no-overwrite rule applies to Globus uploads into FDP too: delete the
destination first or use a sync level that skips existing files.

## 13. GUIs

### fdp-qt (Linux, macOS, Windows)

```sh
./start-fdp-qt.sh --remote /amsc/public/treasure/aoj/data --local ~/data
```

- **Left:** local files. **Right:** the FDP directory (path field accepts
  `/amsc/...`, `public/dune` or URLs).
- **Upload:** drop local files on the FDP pane, or select them and press
  *Upload*. You choose between skipping existing remote files and replacing
  them.
- **Download:** drag FDP entries to the local pane, double-click a file, or
  use *Download*. Existing local files are skipped.
- **Transfers tab:** progress and rate; right-click to cancel, retry or clear.
- **Metadata tab:** storage details and the MetaCat record of the selected
  file (matched by `fn.path`).
- **MetaCat tab:** namespaces, datasets and files, MQL queries, and *Log in*
  for declaring.
- **Declare...** (toolbar or context menu): generate, validate and declare
  records for the selection.
- **Role / Get token:** token lifetime per role. A login URL appears in a
  dialog when htgettoken needs a browser.
- **File → Settings:** endpoints, roles, transfer options, saved as YAML.
  **Help → Diagnostics** runs the `fdp-diag` checks.

### FDP Browser (macOS 14+)

```sh
./start-fdp-browser.sh --path /amsc/public/treasure/aoj/data
```

- **Sidebar:** locations, projects from the roles map, the token state of
  each role (right-click → get token), and the MetaCat session.
- **Table:** sortable listing. Double-click a folder to enter it. Drop Finder
  files to upload.
- **Toolbar:** Download (choose a folder), Upload (optionally replace),
  New Folder, Delete, Declare, MetaCat window, Tokens menu, Inspector.
- **Inspector:** storage details and the MetaCat record.
- **Bottom panel:** transfers (cancel) and log.
- **Settings (⌘,):** saved to `~/.config/fdp/fdp.yaml`.

Stop the GUIs with `./stop-fdp-qt.sh` / `./stop-fdp-browser.sh`.

## Timeouts

`transfer.timeout` (default 600 s) limits metadata requests (PROPFIND, DELETE,
MKCOL, MetaCat).  File transfers have no total time limit; they are aborted
only when no data has moved for `transfer.stall_timeout` seconds (default 120):

```sh
build/fdp-get --set transfer.stall_timeout=300 /amsc/dune/big/file.root .
FDP_TRANSFER_STALL_TIMEOUT=0 build/fdp-put huge.h5 /amsc/dune/scratch/$USER/   # never abort on stalls
```

A failed download is retried from where it stopped (`*.fdp-part`).
