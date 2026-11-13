# Design of the Fermi Data Platform tools

## Goals

* One implementation of FDP access (storage, tokens, metadata) shared by:
  * the command-line tools,
  * a Qt GUI,
  * a native macOS app,
  * Python.
* Correct dCache semantics:
  * no overwrite;
  * door → pool redirects;
  * checksum verification;
  * per-role WLCG tokens.
* Builds on Linux, macOS and Windows 11, with CMake.

## Layers

```
 fdp-* CLIs (C++)   fdp-qt (Qt6, planned)   FDP Browser.app (SwiftUI, planned)   fdptools (Python)
        |                   |                          |                               |
        |                   |                    fdp_c.h C ABI  <---------  pybind11 _native
        +-------------------+--------------------------+-------------------------------+
                                        libfdp (C++17)
   Client (planning, parallelism)   MetaCat + amsc helpers   third_party_copy   run_diagnostics
   StorageBackend: WebDAV (libcurl) | XRootD (XrdCl)          TokenManager (htgettoken subprocess)
   http (libcurl wrapper)   json (Boost.JSON)   config (yaml-cpp)   checksum (adler32, OpenSSL sha256)
```

### Configuration (`config.cpp`)

* `fdp::Config` is a plain struct.
* Every scalar is reachable through one dotted key in a table of
  setter/getter lambdas.
* The same table drives:
  * YAML (recursive walk to dotted keys),
  * `.env` files and the `FDP_*` environment (name → key mapping that copes
    with `_` inside keys and project names),
  * `--set`,
  * `to_yaml()`.
* Precedence is applied by the order of application: defaults, YAML, `.env`,
  environment, then the command line.
* Unknown keys are errors, so typos do not silently do nothing.

### HTTP (`http.cpp`)

The wrapper uses one libcurl easy handle per request, so it is thread-safe
without sharing.

* **Redirects:** followed with the method kept (`CURLOPT_POSTREDIR`), matching
  `curl -L`. The custom `Authorization` header is not forwarded to other hosts
  (curl's default). dCache pool URLs carry a `dcache-http-uuid` capability, so
  no token is needed there.
* **Uploads:** stream from the file with a seek callback, so curl can rewind
  after a 307.
* **Response sink:** only receives the body of the final 2xx response.
  Redirect and error bodies are kept for error messages.
* **Retries:** `perform_retry` retries transport errors, 429 and 502–504 with
  exponential backoff. It is only used for idempotent requests.

### Tokens (`token.cpp`)

* **No vault code is reimplemented.** `TokenManager::get` runs
  `htgettoken -a <vault> -i <issuer> [-r <role>] -o <file> --minsecs=...`.
  It adds `--nooidc` when browser logins are not allowed, and `--headless`
  when the URL should be printed instead of opening a browser (GUIs).
* **Token identity:** (issuer, role), text form `ISSUER:ROLE`.  The issuer
  of a project's roles is `roles.<project>.issuer`, else `token.issuer`
  (`TokenManager::spec_for`); `TokenManager::spec` parses role references
  (bare roles resolve through the roles map).  Discovered tokens are reused,
  and considered by the storage-scope fallback, only for their own issuer.
* **Token files:** one per (issuer, role),
  `fdp_bt_u<uid>_<issuer>_<role>` in `token.dir`, `$XDG_RUNTIME_DIR` or the
  temporary directory. Read and write roles therefore coexist.
* **Refresh:** a token is fetched again when fewer than
  `token.min_lifetime` seconds remain.
* **Serialisation:** a mutex serialises htgettoken runs.
* **JWT decoding** has no signature check and is used for:
  * expiry,
  * WLCG `scope` (storage.read/create/modify, with paths matched absolutely or
    relative to `/amsc`),
  * `wlcg.groups`,
  * diagnostics.
* **Role resolution:**
  * public WebDAV reads are anonymous;
  * otherwise `/amsc/<project>` maps through the `roles` table;
  * `--role` forces a role;
  * `$BEARER_TOKEN(_FILE)` overrides when no role is forced.
* **XRootD:** the FDP xrootd door rejects anonymous access, so the XRootD
  backend asks for a token even for public paths (`anonymous_ok=false`).

### Storage backends

`StorageBackend` defines `stat`, `list`, `mkdir`, `remove`, `download`,
`upload` and `read`.

**WebDAV** (`webdav.cpp`)

* Listing and stat use `PROPFIND` (Depth 0/1) with an explicit body that also
  requests the dCache `Checksums` property
  (`http://www.dcache.org/2013/webdav`).
* `parse_multistatus` (Boost.PropertyTree) matches elements by local name, so
  any namespace prefix works. It handles absolute hrefs and percent-encoding,
  and only uses `200` propstats.
* `MKCOL` creates directories. `DELETE` removes files and empty directories.

**XRootD** (`xrootd.cpp`, optional, `-DFDP_WITH_XROOTD`)

* Uses XrdCl `FileSystem` for stat, dirlist, mkdir and rm.
* `CopyProcess` does the transfers, with a progress and cancel handler.
* Checksums come from `Query(Checksum)`.
* The token goes through XrdCl's `ztn` security plugin, which reads
  `$BEARER_TOKEN_FILE`; each role gets its own channel `root://<role>@host`
  (D8: the FDP door ignores an `authz` CGI token).

### Data flow: download (WebDAV)

1. `Client::get` stats each source, expands directories (`list` recursive)
   into jobs, and maps them to local paths with cp -r semantics. It then
   applies the existing-file policy (fail / `--skip-existing` / `-f`).
2. Jobs run in an OpenMP `parallel for schedule(dynamic,1)`
   (`transfer.parallel` threads). The loop is serial when built without
   OpenMP.
3. Per file, `GET door/path` is sent with `Want-Digest: adler32` (and `Range`
   for `--resume`). The door answers 302 to `pool?dcache-http-uuid=...`; curl
   follows, and the pool streams the data and a `Digest: adler32=...` header.
4. Bytes go to `DEST.fdp-part` while adler32 is computed on the fly. After
   the transfer the value is compared with the `Digest` header, or with the
   PROPFIND checksum if the header is absent.
5. On a match the file is renamed to `DEST`. On a mismatch the partial file
   is removed and the item fails with `Checksum`. Transient errors are
   retried up to `transfer.retries` times.

### Data flow: upload (WebDAV)

1. `Client::put` plans files and the remote directories they need, and
   creates the directories once (`mkdir -p` semantics, parents first).
2. Per file, a `PROPFIND` checks existence, because dCache refuses overwrites
   ("Operation not permitted"). The file then either fails as Exists, is
   skipped (`--skip-existing`), or is deleted first (`--replace`).
3. The local adler32 is computed, then `PUT door/path` is sent with
   `Digest: adler32=<local>`. For bodies over 1 MiB curl sends
   `Expect: 100-continue`. The door answers 307 to a pool URL before any data
   is sent; curl rewinds (seek callback) and sends the body to the pool,
   which rejects a body whose digest does not match.
4. After `201`, a `PROPFIND` compares the remote size and adler32 with the
   local values.
5. Transient failures delete any partial remote file and retry.

### Third-party copy (`tpc.cpp`)

* Sends HTTP `COPY` with the headers from the FDP documentation:
  `Secure-Redirection: 1`, `X-No-Delegate: 1`, `Credential: none`, plus
  `Source:` (pull) or `Destination:` (push).
* The remote side's token goes in `TransferHeaderAuthorization`.
* The response is a dCache perf-marker stream. Bytes are taken from
  `Stripe Bytes Transferred`, and success requires a final `success:` line.

### MetaCat and AmSC (`metacat.cpp`, `amsc_metadata.cpp`)

**MetaCat client**

* A REST client following fermitools/metacat `webapi.py`.
* Reads are anonymous.
* `login` exchanges an htgettoken bearer token at
  `<auth>/auth?method=token&username=U` for an `X-Authentication-Token`. The
  session is stored mode 600 in its own file, so the official client's
  `~/.token_library` is not touched.
* Responses can be `application/json` (optionally `{"results"}` /
  `{"error"}`) or `application/json-seq` (RS-prefixed lines). Both are
  normalised to one JSON value.
* HTTP 488 (invalid metadata) and 400 map to `Usage`, 409 to `Exists`.
* Writes are not retried.
* `find_by_path` does an indexed name query filtered on `fn.path`, which takes
  about 0.1 s. It falls back to an `fn.path` query (about 2 s) when the
  MetaCat name carries directories.

**AmSC helpers**

* `generate_local` and `generate_remote` mirror the FDP example scripts.
  Records contain name, size, checksums (sha256 and adler32),
  `AmSC.common.{type,description,location}`, `fn.path` and `fn.locations`
  (https and root URLs).
* Options: `nsubdirs` naming, and the bad-name policies abort / ignore / fix.
* Duplicate names are detected before anything is declared.
* `validate` checks the MetaCat and AmSC rules, and warns about namespaces
  containing "test".

### Diagnostics (`diag.cpp`)

`run_diagnostics` checks, each with a timing:

* configuration,
* htgettoken,
* WebDAV (PROPFIND of the public path),
* clock skew from the `Date` header,
* XRootD,
* MetaCat version,
* AmSC data API health,
* cached tokens,
* and for a given path, role and scope coverage.

It switches the token manager to cached-only mode, so it never runs
htgettoken.

### C ABI (`c_api.cpp`, `fdp_c.h`)

* An opaque `fdp_client` with JSON-in/JSON-out functions. No C++ types cross
  the boundary.
* Strings are malloc'd and released with `fdp_free`.
* Return codes are the `fdp::ErrorCode` values.
* Progress and htgettoken-output callbacks are plain C function pointers with
  a `void *user`.
* MetaCat and AmSC operations go through one dispatcher,
  `fdp_metacat(op, args_json)`, so new operations do not change the ABI.

### Python (`python/bindings.cpp`, `src/fdptools`)

* pybind11 binds the C++ API directly, not the C ABI.
* Every network call releases the GIL.
* Progress and output callbacks re-acquire it on libfdp worker threads.
* `fdp::Error` becomes `FDPError(message, code, name, http_status)`.
* `fdptools.FDP` and `MetaCatAPI` add a Pythonic facade with JSON decoded to
  dicts and lists.
* Wheels are built with scikit-build-core and carry libfdp next to the
  extension (rpath `@loader_path` / `$ORIGIN`).

## Threading model

* A `Client` may be shared between threads.
* Backends are created lazily under a mutex.
* Each request has its own curl handle.
* The token manager serialises htgettoken runs.
* Transfers of independent files run in parallel (OpenMP). Callbacks
  therefore arrive on worker threads, and UIs must marshal them to their main
  thread.
* `Client::reconfigure` (and `fdp_config_set`) replaces the backends and must
  not run concurrently with transfers.
* Cancellation:
  * a progress callback returning false aborts that file (curl aborts the
    transfer and the item is reported as `cancelled`);
  * `TransferOptions::cancel` (`std::atomic<bool>`) cancels all remaining
    files.

## Security notes

* Bearer tokens and MetaCat sessions are never logged or printed. The
  exceptions are explicit requests: `fdp-token show --raw` and `env`.
  `TokenInfo::to_json` omits the raw token.
* Token caches and the MetaCat session are written atomically (temp file plus
  rename) with mode 600 and umask 077.
* Public WebDAV reads are sent without `Authorization`, so tokens are not
  exposed needlessly. This also avoids rejections caused by mismatched
  scopes.
* curl does not forward the `Authorization` header across a redirect to
  another host. dCache pool URLs carry their own capability.
* XRootD authenticates with the token through `ztn` (TLS is required by
  the plugin); the token is not part of the URL.
* JWT signatures are not checked locally; the decoded claims are advisory
  (expiry, scope hints). The storage and MetaCat servers enforce access.
* Passwords never pass through libfdp; authentication is delegated to
  htgettoken and vault (OIDC, Kerberos, ssh-agent).

## GUIs (planned)

### `fdp-qt` (Qt6 Widgets, C++)

* Links libfdp directly.
* Layout: a split view with the local filesystem on the left and a lazily
  loaded FDP tree (PROPFIND per expanded directory) on the right.
* A transfer queue with per-file progress, cancel and retry.
* A metadata panel: the MetaCat record of the selected file, via
  `find_by_path`.
* A MetaCat tab (namespaces → datasets → files, MQL box), a declare dialog
  with AmSC fields prefilled, and a role/token status bar.
* Threading:
  * Work runs as `QRunnable`s in a `QThreadPool`.
  * Results and progress return through queued signals; widgets are never
    touched from a worker.
  * Token logins use headless htgettoken, with the URL delivered through the
    output callback and opened with `QDesktopServices`.
* Tested with QtTest and CppUnit for the models.

### FDP Browser (SwiftUI, macOS 14+)

* Uses libfdp through the C ABI. A module map exposes `fdp_c.h`, and
  `LibFDP.swift` wraps it in Swift types decoded from JSON with `Codable`.
* Progress callbacks are bridged to `AsyncStream`.
* UI: `NavigationSplitView` and `Table`; state uses the Observation framework.
* The Globus refresh token is kept in the Keychain.
* The project is generated with XcodeGen and built with xcodebuild. Signing
  follows `Apple-Develop-Signing-Instructions.md`. Tested with XCTest.
