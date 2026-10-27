"""Shell completion: the hidden helper options and the zsh / bash scripts, against the mock dCache."""

import os
import select
import shutil
import subprocess
import sys
import time

import pytest

from conftest import ROOT

ZSH_DIR = os.path.join(ROOT, "completions", "zsh")
BASH_SCRIPT = os.path.join(ROOT, "completions", "bash", "fdp")


def lines(r):
    assert r.returncode == 0, r.stderr
    return r.stdout.splitlines()


def test_complete_options(run):
    table = {}
    for line in lines(run("fdp-get", "--complete-options", token=False)):
        long, short, value, desc = line.split("\t")
        table[long] = (short, value)
    assert table["--parallel"] == ("-j", "N")
    assert table["--cwd"] == ("", "DIR")
    assert table["--protocol"] == ("", "webdav|xrootd")
    assert table["--resume"] == ("", "")
    assert table["--recursive"] == ("-R", "")
    assert "--complete-options" not in table and "--arg" not in table
    # the hidden helpers of fdp-ls are not listed either
    assert not [l for l in lines(run("fdp-ls", "--complete-options", token=False)) if l.startswith("--complete")]


def test_complete_remote(run, mock):
    (mock.root / "amsc" / "public" / "dune" / "sub dir").mkdir()
    (mock.root / "amsc" / "public" / "dune" / ".hidden").write_text("x")
    assert lines(run("fdp-ls", "--complete=public/d", token=False)) == ["public/dune/"]
    assert lines(run("fdp-ls", "--complete=/amsc/public/dune/", token=False)) == [
        "/amsc/public/dune/hello.txt", "/amsc/public/dune/sub dir/"]
    assert lines(run("fdp-ls", "--complete=/amsc/public/dune/.", token=False)) == ["/amsc/public/dune/.hidden"]
    assert lines(run("fdp-ls", "--complete=" + mock.url + "/amsc/pu", token=False)) == [mock.url + "/amsc/public/"]
    # relative to the fdp-cd directory, and to --cwd on the command line
    assert run("fdp-cd", "public", token=False).returncode == 0
    assert lines(run("fdp-ls", "--complete=du", token=False)) == ["dune/"]
    assert lines(run("fdp-ls", "--cwd", "/amsc/public/dune", "--complete=h", token=False)) == ["hello.txt"]
    assert lines(run("fdp-ls", "--complete=../du", token=False)) == ["../dune/"]
    # protected directory: nothing without a token, never a login, exit 0
    t = time.time()
    r = run("fdp-ls", "--complete=/amsc/dune/", token=False)
    assert r.returncode == 0 and r.stdout == "" and r.stderr == ""
    assert time.time() - t < 10
    assert lines(run("fdp-ls", "--complete=/amsc/dune/pr")) == ["/amsc/dune/private.dat"]
    # unreachable server: quiet and quick
    t = time.time()
    r = run("fdp-ls", "--server", "https://127.0.0.1:9", "--complete=/amsc/x", token=False)
    assert r.returncode == 0 and r.stdout == "" and time.time() - t < 10


@pytest.mark.skipif(not hasattr(os, "getuid"), reason="POSIX: per-uid 0700 cache directory")
def test_complete_cache(run, mock, tmp_path):
    assert lines(run("fdp-ls", "--complete=/amsc/public/dune/", token=False)) == ["/amsc/public/dune/hello.txt"]
    cache = tmp_path / "run" / ("fdp-complete-u%d" % os.getuid())
    assert cache.is_dir() and (cache.stat().st_mode & 0o077) == 0 and len(list(cache.iterdir())) == 1
    (mock.root / "amsc" / "public" / "dune" / "new.txt").write_text("n")
    assert lines(run("fdp-ls", "--complete=/amsc/public/dune/", token=False)) == ["/amsc/public/dune/hello.txt"]
    assert "/amsc/public/dune/new.txt" in lines(run("fdp-ls", "--complete=/amsc/public/dune/", token=False,
                                                    extra_env={"FDP_COMPLETE_TTL": "0"}))
    # a cache directory others can read is not used
    cache.chmod(0o755)
    (mock.root / "amsc" / "public" / "dune" / "newer.txt").write_text("n")
    assert "/amsc/public/dune/newer.txt" in lines(run("fdp-ls", "--complete=/amsc/public/dune/", token=False))


def test_complete_roles_and_keys(run):
    roles = lines(run("fdp-ls", "--set", "roles.icarus.read=icarusana", "--complete-roles", token=False))
    assert {"duneread", "dunewrite", "amscana", "icarusana"} <= set(roles)
    assert "storage.cwd" in lines(run("fdp-ls", "--complete-keys", token=False))


# ------------------------------------------------------------------ bash

BASH_DRIVER = r'''
source "$1"; shift
COMP_WORDS=("$@"); COMP_CWORD=$(( $# - 1 )); COMP_LINE="$*"; COMP_POINT=${#COMP_LINE}
_fdp
printf '%s\n' "${COMPREPLY[@]}"
'''


@pytest.fixture
def bash_complete(bindir, env, tmp_path):
    bash = shutil.which("bash")
    if not bash or sys.platform == "win32":
        pytest.skip("bash not available (on Windows only Git Bash, which the script does not target)")
    e = dict(env, PATH=bindir + os.pathsep + env["PATH"])

    def _complete(*words, extra_env=None):
        r = subprocess.run([bash, "--norc", "--noprofile", "-c", BASH_DRIVER, "fdp", BASH_SCRIPT, *words],
                           env=dict(e, **(extra_env or {})), cwd=str(tmp_path), capture_output=True, text=True,
                           timeout=60)
        assert r.returncode == 0, r.stderr
        return [l for l in r.stdout.splitlines() if l]
    return _complete


def test_bash_completion(bash_complete, run, tmp_path):
    (tmp_path / "results.h5").write_text("r")
    assert bash_complete("fdp-ls", "public/d") == ["public/dune/"]
    assert bash_complete("fdp-ls", "/amsc/public/dune/he") == ["/amsc/public/dune/hello.txt"]
    assert bash_complete("fdp-get", "--resu") == ["--resume"]
    assert bash_complete("fdp-get", "--protocol", "x") == ["xrootd"]
    assert bash_complete("fdp-get", "--protocol", "=", "w") == ["webdav"]      # plain bash splits at '='
    assert bash_complete("fdp-ls", "--cwd", "/amsc/public", "du") == ["dune/"]
    assert bash_complete("fdp-ls", "--cwd", "=", "/amsc/public", "du") == ["dune/"]
    assert bash_complete("fdp-ls", "--set", "storage.c") == ["storage.cwd="]
    assert "dunewrite" in bash_complete("fdp-token", "get", "--role", "dune")
    assert bash_complete("fdp-token", "wh") == ["which"]
    assert bash_complete("fdp-token", "which", "public/d") == ["public/dune/"]
    assert bash_complete("fdp-cd", "public/dune/") == []                      # directories only
    assert bash_complete("fdp-put", "res") == ["results.h5"]                  # local source
    assert bash_complete("fdp-put", "results.h5", "public/d") == ["public/dune/"]
    assert bash_complete("fdp-get", "public/dune/hello.txt", "res") == ["results.h5"]
    assert run("fdp-cd", "public", token=False).returncode == 0
    assert bash_complete("fdp-rm", "du") == ["dune/"]


# ------------------------------------------------------------------ zsh

def zsh_complete(bindir, env, cwd, inputs, delay=2.0):
    """Type each input (ending in TAB) into an interactive zsh -f with the _fdp
    function on $fpath; return the edit buffer after each."""
    import pty
    out = os.path.join(cwd, "zsh-buffers.txt")
    # openpty + Popen rather than pty.fork: the mock server runs threads.
    fd, slave = pty.openpty()
    e = dict(env, PS1="> ", TERM="xterm", PATH=bindir + os.pathsep + env["PATH"])
    proc = subprocess.Popen(["zsh", "-f", "-i"], stdin=slave, stdout=slave, stderr=slave, cwd=cwd, env=e,
                            start_new_session=True)
    os.close(slave)

    def drain(t):
        end = time.time() + t
        while time.time() < end:
            if select.select([fd], [], [], 0.05)[0]:
                try:
                    os.read(fd, 65536)
                except OSError:
                    return

    def send(s):
        os.write(fd, s.encode())

    try:
        drain(1.0)
        send("fpath=(%s $fpath); autoload -Uz compinit; compinit -u -d %s.zcd\n" % (ZSH_DIR, out))
        send("_dump() { print -r -- \"[$BUFFER]\" >> %s }; zle -N _dump; bindkey '^X' _dump\n" % out)
        drain(2.0)
        for s in inputs:
            send(s)
            drain(delay)
            send("\x18")
            drain(0.5)
            send("\x15")
            drain(0.3)
        send("exit\n")
        drain(0.5)
    finally:
        os.close(fd)
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
    with open(out) as f:
        return [l[1:-1] for l in f.read().splitlines()]


@pytest.mark.skipif(not shutil.which("zsh") or sys.platform == "win32", reason="zsh not available")
def test_zsh_completion(bindir, env, tmp_path, mock):
    (tmp_path / "results.h5").write_text("r")
    (mock.root / "amsc" / "public" / "dune" / "a b").mkdir()
    got = zsh_complete(bindir, env, str(tmp_path), [
        "fdp-ls public/d\t",
        "fdp-ls /amsc/public/dune/a\t",
        "fdp-get --resu\t",
        "fdp-get --protocol x\t",
        "fdp-ls --cwd=/amsc/public/d\t",
        "fdp-ls --set storage.c\t",
        "fdp-token wh\t",
        "fdp-put res\t",
        "fdp-put results.h5 public/d\t",
    ])
    assert got == [
        "fdp-ls public/dune/",
        "fdp-ls /amsc/public/dune/a\\ b/",
        "fdp-get --resume ",
        "fdp-get --protocol xrootd ",
        "fdp-ls --cwd=/amsc/public/dune/",
        "fdp-ls --set storage.cwd=",
        "fdp-token which ",
        "fdp-put results.h5 ",
        "fdp-put results.h5 public/dune/",
    ]



def test_bash_completion_no_glob_and_tilde(bash_complete, mock, tmp_path, env):
    # Review: remote names with * ? [ were expanded against the local cwd,
    # and --config ~/x.yaml reached fdp-ls with an unexpanded ~.
    (mock.root / "amsc" / "public" / "dune" / "a*b").mkdir()
    (tmp_path / "aXb").mkdir()            # matches the glob a*b in the cwd
    assert bash_complete("fdp-ls", "/amsc/public/dune/a") == ["/amsc/public/dune/a*b/"]
    home = tmp_path / "home"
    home.mkdir()
    with open(env["FDP_CONFIG"]) as f:
        (home / "alt.yaml").write_text(f.read())
    # FDP_CONFIG points nowhere: completion works only if ~/alt.yaml is read
    bad = {"HOME": str(home), "FDP_CONFIG": str(tmp_path / "missing.yaml")}
    assert bash_complete("fdp-ls", "--config", "~/alt.yaml", "/amsc/public/d", extra_env=bad) == ["/amsc/public/dune/"]
    assert bash_complete("fdp-ls", "--config", "=", "~/alt.yaml", "/amsc/public/d", extra_env=bad) == ["/amsc/public/dune/"]


@pytest.mark.skipif(not shutil.which("zsh") or sys.platform == "win32", reason="zsh not available")
def test_zsh_completion_set_value_and_tilde(bindir, env, tmp_path, mock):
    home = tmp_path / "home"
    home.mkdir()
    with open(env["FDP_CONFIG"]) as f:
        (home / "alt.yaml").write_text(f.read())
    e = dict(env, HOME=str(home), FDP_CONFIG=str(tmp_path / "missing.yaml"))
    got = zsh_complete(bindir, e, str(tmp_path), [
        "fdp-ls --set=storage.cwd=/amsc/pub\t",       # a value, not a key, after --set=key=
        "fdp-ls --config ~/alt.yaml /amsc/public/d\t",
    ])
    assert got[0] != "fdp-ls --set=storage.cwd=/amsc/pubstorage." and "storage.cwd=storage" not in got[0], got
    assert got[1] == "fdp-ls --config ~/alt.yaml /amsc/public/dune/", got
