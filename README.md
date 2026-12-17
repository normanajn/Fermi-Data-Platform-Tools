# Fermi Data Platform Tools

Command-line tools, a C/C++ library and Python bindings for the
[Fermi Data Platform](https://fnal-scd.github.io/fdpdocs/) (FDP):

- **Storage**: list, download and upload files on the FDP dCache (`amsc.fnal.gov`)
  over HTTPS/WebDAV or XRootD.  Transfers are parallel, adler32-verified and
  resumable.  The tools respect dCache's no-overwrite rule and support server-side
  third-party copy.
- **Metadata**: generate, validate and declare MetaCat metadata with the fields
  the AmSC catalog requires; browse namespaces, datasets and files; run MQL
  queries; find the record for any storage path.
- **Tokens**: [htgettoken](https://github.com/fermitools/htgettoken) bearer
  tokens with one cached token per role (`duneread`, `dunewrite`, `amscana`, …).
  The role for a path is chosen from a configurable roles map.
- **Globus**: transfers through the AmSC data movement API, with PKCE login.

| Interface | What |
|---|---|
| `fdp-ls`, `fdp-tree`, `fdp-get`, `fdp-put`, `fdp-cp`, `fdp-rm`, `fdp-mkdir`, `fdp-stat` | storage (`fdp-tree`: recursive tree view; `fdp-cp`: upload with a required, explicit DEST) |
| `fdp-cd`, `fdp-pwd` | remote working directory for relative paths |
| zsh / bash completion | options, subcommands and remote FDP paths on TAB ([docs/COMPLETION.md](docs/COMPLETION.md), `fdp-completion(7)`) |
| `fdp-tpc` | WebDAV third-party copy (e.g. fndcadoor → amsc) |
| `fdp-meta` | MetaCat / AmSC metadata |
| `fdp-token`, `fdp-diag` | tokens, connectivity and token diagnostics |
| `fdp-globus` | AmSC data movement API (Globus) |
| `libfdp` (C++), `fdp_c.h` (C ABI), `fdptools` (Python) | libraries |

The graphical applications, **fdp-qt** (Qt 6; Linux, macOS, Windows) and **FDP
Browser** (SwiftUI, macOS), and the macOS installer packages are in [Fermi-Data-Platform-GUI](https://github.com/normanajn/Fermi-Data-Platform-GUI),
which builds on this library.

## Quick start

```sh
./bootstrap.sh --install-deps               # dependencies, venv/, build/, tests
source venv/bin/activate
build/fdp-diag
build/fdp-ls -l /amsc/public/treasure/aoj/data
build/fdp-token get --role duneread             # browser login the first time
build/fdp-get /amsc/public/amsc.txt .
build/fdp-put -R mydir /amsc/dune/scratch/$USER/
```

Website: <https://fdp.andrewnorman.org> (sources in [web/](web/)).

Documentation: [INSTALL](docs/INSTALL.md) · [USAGE](docs/USAGE.md) · [TAB completion](docs/COMPLETION.md) ·
[DESIGN](docs/DESIGN.md) · [DECISIONS](docs/DECISIONS.md) ·
[STATUS](docs/STATUS.md) · [TEST MATRIX](docs/TEST_MATRIX.md) · man pages in
`man/` (`MANPATH=$PWD/man man fdp-get`).

Getting access: request the *Fermi Data Platform* affiliation and the
experiment affiliation roles in ServiceNow, as described in the
[FDP getting-started guide](https://fnal-scd.github.io/fdpdocs/getting_started.html).

## License

BSD 3-Clause, Copyright (c) 2026 Fermi National Accelerator Laboratory; see
[COPYING](COPYING).
