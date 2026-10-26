# Enabling TAB completion for the fdp-* tools

The `fdp-*` tools ship completion scripts for **zsh** and **bash**. They
complete:

* option names, and option values where they are known:
  `--protocol webdav|xrootd`, `--role`, `--set` keys, local files;
* subcommands of `fdp-token`, `fdp-meta` and `fdp-globus`;
* local files;
* **remote FDP paths**, listed from the server. Paths can be absolute, relative
  to the `fdp-cd` directory, or URLs.

```sh
fdp-cd /amsc/public/tr<TAB>          # -> fdp-cd /amsc/public/treasure/
fdp-get ao<TAB>                      # aoj/  aoj_tokenized_Feb2026/
fdp-put res<TAB> scr<TAB>            # local results.h5, then remote scratch/
fdp-ls --protocol <TAB>              # webdav  xrootd
fdp-token get --role dune<TAB>       # duneread  dunewrite
```

Reference: `man 7 fdp-completion`.

## 1. Where the scripts are

| Installed from | zsh function | bash script |
|---|---|---|
| `cmake --install build --prefix ~/.local` | `~/.local/share/zsh/site-functions/_fdp` | `~/.local/share/bash-completion/completions/fdp-*` |
| `cmake --install build` (default `/usr/local`) | `/usr/local/share/zsh/site-functions/_fdp` | `/usr/local/share/bash-completion/completions/fdp-*` |
| macOS installer package (`FDP-Browser-*.pkg`, command-line tools selected) | `/usr/local/share/zsh/site-functions/_fdp` | `/usr/local/share/bash-completion/completions/fdp-*` |
| Source checkout, not installed | `completions/zsh/_fdp` | `completions/bash/fdp` |

The bash script is installed once under each tool name (`fdp-ls`, `fdp-get`,
...) because bash-completion looks files up by command name. All the copies
are identical: sourcing any one of them registers every tool.

The tools have to be on `PATH`: completion runs `fdp-ls` and the tool being
completed.

## 2. zsh

zsh loads `_fdp` from a directory on `$fpath` when `compinit` runs. The
directory must be on `$fpath` **before** `compinit` is called.

**Prefix `/usr/local`, or the macOS package.** Nothing to add to `$fpath`:
`/usr/local/share/zsh/site-functions` is already on the default `$fpath` of
macOS `/bin/zsh`, Homebrew zsh and the Linux distribution builds. You only
need completion turned on. If `~/.zshrc` does not call `compinit` yet, add:

```zsh
autoload -Uz compinit && compinit
```

**Prefix `~/.local`.** Add the directory in `~/.zshrc`, before `compinit`:

```zsh
fpath=(~/.local/share/zsh/site-functions $fpath)
autoload -Uz compinit && compinit
```

If `~/.zshrc` already calls `compinit` (or a framework such as oh-my-zsh or
prezto calls it for you), put only the `fpath=` line **above** that call. For
oh-my-zsh, that means above `source $ZSH/oh-my-zsh.sh`.

**Source checkout.**

```zsh
fpath=(/path/to/Fermi-Data-Platform-Tools/completions/zsh $fpath)
path=(/path/to/Fermi-Data-Platform-Tools/build $path)
autoload -Uz compinit && compinit
```

**Load it.** Open a new terminal or run `exec zsh`. `compinit` caches the list
of completion functions in `~/.zcompdump`. If the `fdp-*` tools do not
complete after an install or upgrade, remove the cache and start a new shell:

```zsh
rm -f ~/.zcompdump*; exec zsh
```

## 3. bash

**With bash-completion 2.x** (the `bash-completion` package on Linux,
`brew install bash-completion@2` on macOS, together with a bash 4+ from
Homebrew): nothing to configure. bash-completion loads
`completions/<command>` on the first TAB, both from
`~/.local/share/bash-completion/completions` and from
`/usr/local/share/bash-completion/completions`. Make sure bash-completion
itself is enabled in `~/.bashrc`:

```bash
# Linux: the package usually does this through /etc/profile.d/bash_completion.sh
# macOS with Homebrew:
[[ -r "$HOMEBREW_PREFIX/etc/profile.d/bash_completion.sh" ]] && . "$HOMEBREW_PREFIX/etc/profile.d/bash_completion.sh"
```

**Without bash-completion** (for example the macOS system bash 3.2): source
the script yourself in `~/.bashrc`:

```bash
for f in ~/.local/share/bash-completion/completions/fdp-ls \
         /usr/local/share/bash-completion/completions/fdp-ls; do
    [ -r "$f" ] && { . "$f"; break; }
done
```

Use `. /path/to/Fermi-Data-Platform-Tools/completions/bash/fdp` for a source
checkout.

Plain bash, without bash-completion, splits words at `:` and `=`. Paths and
`--opt VALUE` complete normally, but URLs (`https://...`) and `--opt=VALUE`
complete best with bash-completion installed. bash 3.2 has no `compopt`, so
it adds a space after a completed remote directory: press Backspace before
the next TAB.

## 4. Check that it works

```sh
zsh:   print ${_comps[fdp-ls]}           # -> _fdp
bash:  complete -p fdp-ls                # -> complete -o filenames -F _fdp fdp-ls
both:  fdp-ls --complete=/amsc/public/   # remote candidates, one per line
```

`fdp-ls --complete=PREFIX` is the helper that the scripts call. If it prints
names, the server side works and any remaining problem is in the shell
set-up.

## 5. Remote paths and tokens

* Completion **never logs in** and never runs htgettoken. It uses a cached
  token, `$BEARER_TOKEN` or `$BEARER_TOKEN_FILE`, or no token at all under
  `/amsc/public`.
* A protected directory completes to **nothing** until a token for its role
  is cached. Get the token once, for example `fdp-token get --role duneread`;
  any command that reads the directory also caches it.
* Relative paths complete under the remote working directory (`fdp-pwd`).
  Options already typed on the line are taken into account, for example
  `fdp-ls --cwd /amsc/public tr<TAB>`.
* Each lookup gives up after 2 s (connect) / 4 s (total) and prints nothing on
  errors, so a slow or unreachable door never blocks the shell.
* Listings are cached for 30 s, so repeated TABs in one directory do not
  query the server again. Set `FDP_COMPLETE_TTL=0` to always list fresh, or
  another number of seconds. The cache lives in
  `$XDG_RUNTIME_DIR/fdp-complete-u<uid>`, or the temporary directory, and is
  used only if that directory belongs to you and is not accessible to others.

## 6. Troubleshooting

| Symptom | Cause / fix |
|---|---|
| zsh: TAB offers local files for `fdp-ls` | `_fdp` not loaded: directory not on `$fpath` before `compinit`, or a stale `~/.zcompdump` (`rm -f ~/.zcompdump*; exec zsh`) |
| bash: `complete -p fdp-ls` says "no completion specification" | no bash-completion and the script not sourced (section 3); with bash-completion it appears only after the first TAB |
| options complete, remote paths do not | `fdp-ls` not on `PATH`, or no cached token for that area (`fdp-diag /amsc/<project>`, `fdp-token get --role ROLE`) |
| remote names lag behind the server | 30 s listing cache: wait, or `FDP_COMPLETE_TTL=0` |
| new options of an upgraded tool missing in zsh | the option table is cached per shell: start a new shell |
| Windows | no PowerShell completion yet |
