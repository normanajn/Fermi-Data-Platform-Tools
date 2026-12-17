# Fermi Data Platform Tools

Command-line tools (`fdp-*`) and a Python API (`fdptools`) for the
[Fermi Data Platform](https://fnal-scd.github.io/fdpdocs/) (FDP):

- **Storage:** list, download and upload files on the FDP dCache
  (`amsc.fnal.gov`) over HTTPS/WebDAV. Transfers run in parallel and are
  verified with adler32.
- **Metadata:** generate, validate and declare MetaCat / AmSC metadata, browse
  datasets, run MQL queries.
- **Tokens:** bearer tokens per role through `htgettoken`.
- **Globus:** transfers through the AmSC data movement API.

## Install

```sh
python3 -m pip install Fermi-Data-Platform-Tools
```

or, for the commands only, `pipx install --include-deps Fermi-Data-Platform-Tools`
(`--include-deps` also puts `htgettoken` on your PATH).

Wheels: Linux x86_64 and aarch64 (glibc 2.28 or later: EL 8+, Ubuntu 20.04+),
macOS 14+ on Apple silicon; Python 3.9 and later.
Windows 10/11: through WSL2, see below.

**Linux:** the dependency `gssapi` (Kerberos, used by `htgettoken`) has no Linux
wheels and is compiled during installation. Install its prerequisites first:

```sh
sudo dnf install gcc krb5-devel python3-devel        # RHEL, AlmaLinux, Fedora
sudo apt install gcc libkrb5-dev python3-dev         # Debian, Ubuntu
```

**Windows:** supported through WSL2, with the Linux package. In PowerShell run
`wsl --install -d Ubuntu`, then follow the Debian/Ubuntu steps above in the Ubuntu
terminal. Windows drives are under `/mnt/c`. Native Windows Python is not supported.

**`htgettoken`:** this package depends on
[Fermi-Data-Platform-htgettoken](https://pypi.org/project/Fermi-Data-Platform-htgettoken/).
The PyPI project called `htgettoken` is the upstream version and installs the same
module; if you have it in the same environment, remove it first
(`pip uninstall htgettoken`).

**XRootD:** the wheels have no `root://` support. Build from source with the XRootD
client installed to get it:
`pip install --no-binary Fermi-Data-Platform-Tools Fermi-Data-Platform-Tools`
(needs a C++17 compiler, CMake, libcurl, OpenSSL, Boost 1.75+ and yaml-cpp).

## Use

```sh
fdp-diag                                       # endpoints, htgettoken, tokens
fdp-ls -l /amsc/public/treasure/aoj/data       # public data needs no token
fdp-get /amsc/public/amsc.txt .
fdp-token get --role duneread                  # browser login the first time
fdp-put -R ./results /amsc/dune/scratch/$USER/
```

```python
import fdptools

fdp = fdptools.FDP()
for e in fdp.ls("/amsc/public/treasure/aoj/data"):
    print(e.name, e.size)
fdp.get("/amsc/public/amsc.txt", "/tmp/")
```

Documentation:
[usage](https://github.com/normanajn/Fermi-Data-Platform-Tools/blob/main/docs/USAGE.md) ·
[installation](https://github.com/normanajn/Fermi-Data-Platform-Tools/blob/main/docs/INSTALL.md) ·
[shell completion](https://github.com/normanajn/Fermi-Data-Platform-Tools/blob/main/docs/COMPLETION.md) ·
[source](https://github.com/normanajn/Fermi-Data-Platform-Tools)

BSD 3-Clause, Copyright (c) 2026 Fermi National Accelerator Laboratory.
