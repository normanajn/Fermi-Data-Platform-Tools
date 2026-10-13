# Fermi Data Platform Tools

Command-line tools, a C++ library (`libfdp`) with a C ABI and Python bindings,
and (in progress) Qt and native macOS GUIs for the
[Fermi Data Platform](https://fnal-scd.github.io/fdpdocs/): listing,
downloading and uploading files on the FDP dCache (`amsc.fnal.gov`) over
HTTPS/WebDAV or XRootD, and declaring metadata to MetaCat / the AmSC catalog.

Tokens are obtained with [htgettoken](https://github.com/fermitools/htgettoken);
`libfdp` keeps one token per role so read and write roles do not overwrite
each other.

```sh
./bootstrap.sh                       # deps, venv/, build/
build/fdp-ls -l /amsc/public/treasure/aoj/data
build/fdp-token get -r duneread      # browser login the first time
build/fdp-get /amsc/dune/some/file.h5 .
build/fdp-put -r mydir /amsc/dune/scratch/   # uses dunewrite
```

See [docs/INSTALL.md](docs/INSTALL.md), [docs/USAGE.md](docs/USAGE.md),
[docs/DESIGN.md](docs/DESIGN.md) and [docs/STATUS.md](docs/STATUS.md).
