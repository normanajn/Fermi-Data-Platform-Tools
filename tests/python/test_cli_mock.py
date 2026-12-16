"""End-to-end tests of the fdp-* CLIs against the mock dCache server."""

import json
import os
import subprocess
import sys
import zlib
from pathlib import Path

import pytest


def adler(data):
    return "%08x" % (zlib.adler32(data) & 0xFFFFFFFF)


def test_ls_public_without_token(run):
    r = run("fdp-ls", "/amsc/public/dune", token=False)
    assert r.returncode == 0, r.stderr
    assert r.stdout.split() == ["hello.txt"]


def test_ls_long_and_json(run):
    r = run("fdp-ls", "-l", "/amsc/public/dune", token=False)
    assert r.returncode == 0
    assert r.stdout.startswith("-")
    assert "hello.txt" in r.stdout
    r = run("fdp-ls", "--json", "/amsc/public", token=False)
    entries = json.loads(r.stdout)
    assert entries[0]["name"] == "dune" and entries[0]["type"] == "dir"


def test_private_needs_token(run, mock):
    r = run("fdp-ls", "/amsc/dune", token=False, extra_env={"FDP_TOKEN_HONOR_ENV": "false"})
    assert r.returncode == 4, (r.returncode, r.stderr)       # Auth: htgettoken not found
    assert "htgettoken" in r.stderr
    r = run("fdp-ls", "/amsc/dune")
    assert r.returncode == 0 and "private.dat" in r.stdout
    # The public read went out without Authorization even with a token in the environment.
    run("fdp-ls", "/amsc/public/dune")
    public = [x for x in mock.state.requests if x[1] == "/amsc/public/dune"]
    assert public and not public[-1][2]


def test_ls_recursive(run, mock):
    (mock.root / "amsc" / "public" / "dune" / "sub").mkdir()
    (mock.root / "amsc" / "public" / "dune" / "sub" / "a.txt").write_text("a")
    r = run("fdp-ls", "-R", "/amsc/public/dune", token=False)
    assert r.stdout.split() == ["hello.txt", "sub/", "sub/a.txt"]


def test_stat(run):
    r = run("fdp-stat", "/amsc/public/dune/hello.txt", token=False)
    assert r.returncode == 0
    assert "adler32:  %s" % adler(b"hello world\n") in r.stdout
    r = run("fdp-stat", "/amsc/public/dune/nope", token=False)
    assert r.returncode == 5


def test_get_verifies_and_renames(run, tmp_path):
    r = run("fdp-get", "-v", "/amsc/dune/private.dat", tmp_path / "out.dat")
    assert r.returncode == 0, r.stderr
    data = (tmp_path / "out.dat").read_bytes()
    assert len(data) == 5000
    assert "adler32:" + adler(data) in r.stdout
    assert not (tmp_path / "out.dat.fdp-part").exists()


def test_get_existing_local(run, tmp_path):
    (tmp_path / "hello.txt").write_text("old")
    r = run("fdp-get", "/amsc/public/dune/hello.txt", str(tmp_path) + "/", token=False)
    assert r.returncode == 6
    assert (tmp_path / "hello.txt").read_text() == "old"
    r = run("fdp-get", "-f", "/amsc/public/dune/hello.txt", str(tmp_path) + "/", token=False)
    assert r.returncode == 0
    assert (tmp_path / "hello.txt").read_text() == "hello world\n"


def test_get_resume(run, tmp_path, mock):
    full = (mock.root / "amsc" / "dune" / "private.dat").read_bytes()
    (tmp_path / "p.dat.fdp-part").write_bytes(full[:1234])
    r = run("fdp-get", "--resume", "-v", "/amsc/dune/private.dat", tmp_path / "p.dat")
    assert r.returncode == 0, r.stderr
    assert (tmp_path / "p.dat").read_bytes() == full


def test_put_and_no_overwrite(run, tmp_path, mock):
    src = tmp_path / "up.bin"
    src.write_bytes(os.urandom(3 << 20))   # > 1 MiB: curl uses Expect: 100-continue across the redirect
    r = run("fdp-put", "-v", src, "/amsc/dune/new/")
    assert r.returncode == 0, r.stderr
    stored = mock.root / "amsc" / "dune" / "new" / "up.bin"
    assert stored.read_bytes() == src.read_bytes()
    assert "adler32:" + adler(src.read_bytes()) in r.stdout
    # dCache semantics: second upload refused unless --replace / --skip-existing
    r = run("fdp-put", src, "/amsc/dune/new/")
    assert r.returncode == 6 and "exists" in r.stderr
    r = run("fdp-put", "--skip-existing", src, "/amsc/dune/new/")
    assert r.returncode == 0 and "skipped" in r.stdout
    src.write_bytes(b"replaced")
    r = run("fdp-put", "--replace", src, "/amsc/dune/new/up.bin")
    assert r.returncode == 0, r.stderr
    assert stored.read_bytes() == b"replaced"


def test_put_without_token_fails(run, tmp_path):
    src = tmp_path / "x.txt"
    src.write_text("x")
    r = run("fdp-put", src, "/amsc/public/dune/x.txt", token=False)
    assert r.returncode == 4


def test_put_recursive_parallel(run, tmp_path, mock):
    tree = tmp_path / "tree"
    for i in range(12):
        d = tree / ("d%d" % (i % 3))
        d.mkdir(parents=True, exist_ok=True)
        (d / ("f%02d.dat" % i)).write_bytes(os.urandom(1000 + i))
    r = run("fdp-put", "-R", "-j", "4", tree, "/amsc/dune/")
    assert r.returncode == 0, r.stderr
    for f in tree.rglob("*.dat"):
        rel = f.relative_to(tmp_path)
        assert (mock.root / "amsc" / "dune" / rel).read_bytes() == f.read_bytes()
    # and back again
    r = run("fdp-get", "-R", "-j", "4", "/amsc/dune/tree", tmp_path / "back")
    assert r.returncode == 0, r.stderr
    for f in tree.rglob("*.dat"):
        assert (tmp_path / "back" / f.relative_to(tree)).read_bytes() == f.read_bytes()


def test_put_retries_transient_failure(run, tmp_path, mock):
    src = tmp_path / "r.txt"
    src.write_text("retry me")
    mock.state.fail_next_put = 1
    r = run("fdp-put", src, "/amsc/dune/r.txt")
    assert r.returncode == 0, r.stderr
    assert (mock.root / "amsc" / "dune" / "r.txt").read_text() == "retry me"


def test_dry_run_changes_nothing(run, tmp_path, mock):
    src = tmp_path / "d.txt"
    src.write_text("d")
    r = run("fdp-put", "-n", src, "/amsc/dune/dry/")
    assert r.returncode == 0 and "would put" in r.stdout
    assert not (mock.root / "amsc" / "dune" / "dry").exists()


def test_mkdir_and_rm(run, mock):
    r = run("fdp-mkdir", "-p", "/amsc/dune/a/b/c")
    assert r.returncode == 0, r.stderr
    assert (mock.root / "amsc" / "dune" / "a" / "b" / "c").is_dir()
    r = run("fdp-mkdir", "/amsc/dune/a")
    assert r.returncode == 6
    (mock.root / "amsc" / "dune" / "a" / "b" / "f.txt").write_text("f")
    r = run("fdp-rm", "-f", "/amsc/dune/a")
    assert r.returncode == 2 and "is a directory" in r.stderr
    r = run("fdp-rm", "-n", "-R", "/amsc/dune/a")
    assert r.stdout.count("would rm") == 4
    r = run("fdp-rm", "-Rf", "/amsc/dune/a")
    assert r.returncode == 0, r.stderr
    assert not (mock.root / "amsc" / "dune" / "a").exists()


def test_rm_prompt_declined(run, mock):
    r = run("fdp-rm", "/amsc/dune/private.dat", input="n\n")
    assert r.returncode == 0
    assert (mock.root / "amsc" / "dune" / "private.dat").exists()


def test_token_tool(run, tmp_path):
    r = run("fdp-token", "list", token=False)
    assert r.returncode == 0
    assert "duneread" in r.stdout and "amscana" in r.stdout
    r = run("fdp-token", "show")
    assert r.returncode == 0 and "tester" in r.stdout
    r = run("fdp-token", "path", "--role", "duneread", token=False)
    assert r.stdout.strip().endswith("_amsc_duneread")
    r = run("fdp-token", "path", "--for", "/amsc/dune/x", "--write", token=False)
    assert r.stdout.strip().endswith("_amsc_dunewrite")
    r = run("fdp-token", "get", "--role", "duneread", "--no-browser", token=False)
    assert r.returncode == 4 and "htgettoken not found" in r.stderr


def test_cached_role_token_is_used(run, tmp_path, env):
    # Simulate a token written by htgettoken for role duneread.
    from conftest import make_jwt
    r = run("fdp-token", "path", "--role", "duneread", token=False)
    path = r.stdout.strip()
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(make_jwt("storage.read:/dune") + "\n")
    r = run("fdp-ls", "/amsc/dune", token=False)
    assert r.returncode == 0, r.stderr
    r = run("fdp-diag", "--json", "/amsc/dune/x", token=False)
    checks = {c["name"]: c for c in json.loads(r.stdout)}
    assert checks["path read"]["status"] == "ok"
    assert checks["path write"]["status"] == "warn"   # no dunewrite token cached


def test_config_override_order(run, tmp_path, mock):
    r = run("fdp-diag", "--show-config", "--set", "transfer.parallel=7", token=False,
            extra_env={"FDP_TRANSFER_PARALLEL": "5"})
    assert "parallel: 7" in r.stdout
    r = run("fdp-diag", "--show-config", token=False, extra_env={"FDP_TRANSFER_PARALLEL": "5"})
    assert "parallel: 5" in r.stdout


def test_usage_errors(run):
    assert run("fdp-get").returncode == 2
    assert run("fdp-ls", "--bogus").returncode == 2
    assert run("fdp-put", "--replace", "--skip-existing", "a", "b").returncode == 2


def test_tpc_pull(run, mock):
    src = mock.url + "/amsc/dune/private.dat"
    original = (mock.root / "amsc" / "dune" / "private.dat").read_bytes()
    # Both ends on the (mock) FDP door: both tokens come from the role map.
    r = run("fdp-tpc", "-v", src, "/amsc/dune/copy.dat")
    assert r.returncode == 0, r.stderr
    assert (mock.root / "amsc" / "dune" / "copy.dat").read_bytes() == original
    r = run("fdp-tpc", src, "/amsc/dune/copy.dat")
    assert r.returncode != 0 and "destination exists" in r.stderr
    from conftest import make_jwt
    tok = mock.root.parent / "other.tok"
    tok.write_text(make_jwt())
    r = run("fdp-tpc", "--other-token-file", tok, src, "/amsc/dune/copy2.dat")
    assert r.returncode == 0, r.stderr
    assert (mock.root / "amsc" / "dune" / "copy2.dat").read_bytes() == original


# ---- regression tests for review findings

def test_failed_upload_verification_removes_remote(run, tmp_path, mock):
    src = tmp_path / "v.bin"
    src.write_bytes(os.urandom(4096))
    mock.state.corrupt_next_put = 1
    r = run("fdp-put", src, "/amsc/dune/v.bin", extra_env={"FDP_TRANSFER_RETRIES": "0"})
    assert r.returncode == 9 and "remote copy was removed" in r.stderr
    assert not (mock.root / "amsc" / "dune" / "v.bin").exists()
    # A later --skip-existing upload must therefore really upload.
    r = run("fdp-put", "--skip-existing", src, "/amsc/dune/v.bin")
    assert r.returncode == 0 and (mock.root / "amsc" / "dune" / "v.bin").read_bytes() == src.read_bytes()


def test_transfer_longer_than_timeout(run, tmp_path, mock):
    # transfer.timeout applies to metadata calls only; a slow but moving
    # download must not be cut off.
    mock.state.slow_get = 3.0
    r = run("fdp-get", "/amsc/dune/private.dat", tmp_path / "slow.dat",
            extra_env={"FDP_TRANSFER_TIMEOUT": "1", "FDP_TRANSFER_RETRIES": "0"})
    assert r.returncode == 0, r.stderr
    assert (tmp_path / "slow.dat").stat().st_size == 5000


def test_duplicate_destination_names(run, tmp_path, mock):
    (mock.root / "amsc" / "dune" / "a").mkdir()
    (mock.root / "amsc" / "dune" / "b").mkdir()
    (mock.root / "amsc" / "dune" / "a" / "x.dat").write_bytes(b"A")
    (mock.root / "amsc" / "dune" / "b" / "x.dat").write_bytes(b"B")
    r = run("fdp-get", "/amsc/dune/a/x.dat", "/amsc/dune/b/x.dat", tmp_path / "out")
    assert r.returncode == 12 and "same destination" in r.stderr
    assert (tmp_path / "out" / "x.dat").read_bytes() == b"A"


def test_put_missing_parent_is_not_found(run, tmp_path):
    src = tmp_path / "p.txt"
    src.write_text("p")
    r = run("fdp-put", "--no-mkdir", src, "/amsc/dune/nope/deeper/p.txt")
    assert r.returncode == 5 and "parent directory missing" in r.stderr


def test_token_scan_uses_plain_htgettoken_output(run, mock, tmp_path):
    # "htgettoken -i amsc -r novaendwrite" without -o writes bt_u<uid>; the
    # role comes from wlcg.groups and the token serves /amsc/novaend reads
    # although the roles map guesses novaendread (htgettoken is not available).
    import json as _json
    import time as _time
    from conftest import b64url
    if not hasattr(os, "getuid"):
        pytest.skip("POSIX uid naming")
    payload = {"sub": "tester", "iss": "https://cilogon.org/fermilab",
               "scope": "storage.read:/amsc/novaend storage.modify:/amsc/novaend",
               "wlcg.groups": ["/amsc/novaendwrite", "/amsc"], "exp": int(_time.time()) + 3600}
    tok = (b64url(_json.dumps({"alg": "RS256"}).encode()) + "." + b64url(_json.dumps(payload).encode()) + ".c2ln")
    tokens = tmp_path / "tokens"
    tokens.mkdir(exist_ok=True)
    f = tokens / ("bt_u%d" % os.getuid())
    f.write_text(tok + "\n")
    os.chmod(str(f), 0o600)
    (mock.root / "amsc" / "novaend").mkdir()
    (mock.root / "amsc" / "novaend" / "a.dat").write_text("x")

    r = run("fdp-token", "scan", token=False)
    assert r.returncode == 0, r.stderr
    assert "novaendwrite" in r.stdout and str(f) in r.stdout
    r = run("fdp-token", "scan", "--json", token=False)
    assert [t["role"] for t in _json.loads(r.stdout)] == ["novaendwrite"]
    r = run("fdp-ls", "/amsc/novaend", token=False)
    assert r.returncode == 0, r.stderr
    assert "a.dat" in r.stdout
    r = run("fdp-diag", "/amsc/novaend", token=False)
    assert "covered by the amsc:novaendwrite token" in r.stdout
    r = run("fdp-token", "which", "/amsc/novaend/a.dat", token=False)
    assert r.returncode == 0, r.stderr
    assert "novaendwrite" in r.stdout and "map wants amsc:novaendread" in r.stdout
    choice = _json.loads(run("fdp-token", "which", "-w", "--json", "/amsc/novaend", token=False).stdout)
    assert choice["reason"] == "mapped" and choice["token"]["role"] == "novaendwrite" and choice["covers"]


def test_dash_r_is_rejected_everywhere(run, mock):
    # -r meant --recursive in fdp-get/put/rm and --role elsewhere until 0.9.1;
    # now role is --role only and recursion is -R in every tool.
    for argv in (("fdp-get", "-r", "/amsc/dune/a", "."), ("fdp-put", "-r", "x", "/amsc/dune/"),
                 ("fdp-rm", "-rf", "/amsc/dune/a"), ("fdp-ls", "-r", "duneread", "/amsc/dune"),
                 ("fdp-token", "get", "-r", "duneread")):
        r = run(*argv, token=False)
        assert r.returncode == 2, argv
        assert "use --role ROLE" in r.stderr and "-R (--recursive)" in r.stderr, r.stderr


def test_cd_pwd_and_relative_paths(run, tmp_path, mock):
    def pwd(**kw):
        r = run("fdp-pwd", "--json", token=False, **kw)
        assert r.returncode == 0, r.stderr
        return json.loads(r.stdout)

    assert pwd() == {"cwd": "/amsc", "url": mock.url + "/amsc", "source": "default (storage.base_path)"}
    r = run("fdp-cd", "public/dune", token=False)
    assert r.returncode == 0 and r.stdout == "", r.stderr
    # user_config_dir(): $XDG_CONFIG_HOME/fdp, %APPDATA%\fdp on Windows (both set by the env fixture)
    config_dir = tmp_path / ("appdata" if os.name == "nt" else "xdg") / "fdp"
    state = config_dir / "cwd"
    assert "cwd: /amsc/public/dune" in state.read_text()
    assert pwd()["cwd"] == "/amsc/public/dune" and Path(pwd()["source"]) == state
    assert run("fdp-pwd", token=False).stdout == "/amsc/public/dune\n"
    # fdp-ls defaults to the working directory; fdp-get takes relative
    # sources from it and defaults DEST to the local directory.
    assert run("fdp-ls", token=False).stdout.split() == ["hello.txt"]
    r = run("fdp-get", "hello.txt", token=False)
    assert r.returncode == 0, r.stderr
    assert (tmp_path / "hello.txt").read_text() == "hello world\n"
    # Not a directory / missing: the state is left alone.
    r = run("fdp-cd", "hello.txt", token=False)
    assert r.returncode == 2 and "not a directory" in r.stderr
    assert run("fdp-cd", "nothere").returncode == 5
    assert pwd()["cwd"] == "/amsc/public/dune"
    # Relative to the current directory, then upload/stat/mkdir/rm there.
    assert run("fdp-cd", "../../dune").returncode == 0
    src = tmp_path / "up.bin"
    src.write_bytes(os.urandom(4096))
    r = run("fdp-put", src)
    assert r.returncode == 0, r.stderr
    assert (mock.root / "amsc" / "dune" / "up.bin").read_bytes() == src.read_bytes()
    st = json.loads(run("fdp-stat", "--json", "up.bin").stdout)
    assert st[0]["path"] == "/amsc/dune/up.bin"
    assert run("fdp-mkdir", "sub").returncode == 0 and (mock.root / "amsc" / "dune" / "sub").is_dir()
    assert run("fdp-rm", "-Rf", "sub").returncode == 0 and not (mock.root / "amsc" / "dune" / "sub").exists()
    # cd - swaps with the previous directory and prints it.
    r = run("fdp-cd", "-", token=False)
    assert r.returncode == 0 and r.stdout == "/amsc/public/dune\n", r.stderr
    assert json.loads(run("fdp-cd", "--json", "-").stdout) == {"cwd": "/amsc/dune", "previous": "/amsc/public/dune"}
    # Precedence: --cwd > FDP_STORAGE_CWD > state file; FDP_SESSION selects another state file.
    e = {"FDP_STORAGE_CWD": "/amsc/public"}
    assert pwd(extra_env=e) == {"cwd": "/amsc/public", "url": mock.url + "/amsc/public",
                                "source": "environment (FDP_STORAGE_CWD)"}
    assert run("fdp-ls", "--cwd", "/amsc/public/dune", token=False, extra_env=e).stdout.split() == ["hello.txt"]
    assert pwd(extra_env={"FDP_SESSION": "1234"})["cwd"] == "/amsc"
    assert run("fdp-cd", "--no-check", "/amsc/dune/later", extra_env={"FDP_SESSION": "1234"}).returncode == 0
    assert pwd(extra_env={"FDP_SESSION": "1234"})["cwd"] == "/amsc/dune/later"
    assert (config_dir / "cwd.1234").is_file()
    assert pwd()["cwd"] == "/amsc/dune"
    # A URL is accepted only on the configured endpoint; no argument resets.
    assert run("fdp-cd", mock.url + "/amsc/public", token=False).returncode == 0
    assert pwd()["cwd"] == "/amsc/public"
    r = run("fdp-cd", "--no-check", "https://elsewhere.invalid:2880/amsc/public", token=False)
    assert r.returncode == 2 and "configured endpoint" in r.stderr
    assert run("fdp-cd", token=False).returncode == 0 and pwd()["cwd"] == "/amsc"


@pytest.mark.skipif(not hasattr(os, "fork") or sys.platform == "win32", reason="needs RLIMIT_FSIZE")
def test_get_fails_when_buffered_flush_fails(bindir, env, tmp_path, mock):
    # Issue #1: fwrite only fills the stdio buffer; with a 10-byte file size
    # limit the flush in fclose fails (EFBIG).  The download must fail, leave
    # no truncated file and keep an existing destination intact.
    import resource
    import signal
    (mock.root / "amsc" / "public" / "dune" / "a100.dat").write_bytes(b"a" * 100)

    def limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (10, 10))

    def get(*args):
        return subprocess.run([os.path.join(bindir, "fdp-get"), "--json", *args], env=env, cwd=str(tmp_path),
                              capture_output=True, text=True, timeout=60, preexec_fn=limit)

    r = get("/amsc/public/dune/a100.dat", "fresh.dat")
    assert r.returncode != 0, r.stdout
    assert '"status":"failed"' in r.stdout.replace(" ", "") and "write error" in r.stdout
    assert not (tmp_path / "fresh.dat").exists() and not (tmp_path / "fresh.dat.fdp-part").exists()
    old = tmp_path / "existing.dat"
    old.write_bytes(b"old")
    r = get("-f", "/amsc/public/dune/a100.dat", str(old))
    assert r.returncode != 0 and old.read_bytes() == b"old"


@pytest.mark.skipif(sys.platform == "win32", reason="symlinks")
def test_put_recursive_symlinks_stay_in_destination(run, tmp_path, mock):
    # Issue #2: remote names are lexical; file links upload under their own
    # name, directory links are not followed, nothing leaves the destination.
    top = tmp_path / "a" / "b"
    src = top / "src"
    (src / "sub").mkdir(parents=True)
    (tmp_path / "a" / "b" / "sibling.txt").write_text("sibling")
    (tmp_path / "ancestor.txt").write_text("ancestor")
    (tmp_path / "outdir").mkdir()
    (tmp_path / "outdir" / "x.txt").write_text("x")
    (src / "real.txt").write_text("real")
    os.symlink("../sibling.txt", src / "link.txt")
    os.symlink("../../../../ancestor.txt", src / "sub" / "deep.txt")
    os.symlink(str(tmp_path / "outdir"), src / "dirlink")
    r = run("fdp-put", "--dry-run", "--json", "-R", src, "/amsc/dune/target")
    items = json.loads(r.stdout)["items"]
    planned = sorted(i["destination"] for i in items if i["status"] == "planned")
    assert planned == ["/amsc/dune/target/link.txt", "/amsc/dune/target/real.txt",
                       "/amsc/dune/target/sub/deep.txt"], r.stdout
    skipped = [i for i in items if i["status"] == "skipped"]
    assert len(skipped) == 1 and skipped[0]["source"].endswith("dirlink") and "not followed" in skipped[0]["error"]
    # a real upload with --replace touches only the destination tree
    (mock.root / "amsc" / "dune" / "sibling.txt").write_text("remote sibling, must survive")
    r = run("fdp-put", "--replace", "-R", src, "/amsc/dune/target")
    assert r.returncode == 0, r.stderr
    assert (mock.root / "amsc" / "dune" / "target" / "link.txt").read_text() == "sibling"
    assert (mock.root / "amsc" / "dune" / "target" / "sub" / "deep.txt").read_text() == "ancestor"
    assert (mock.root / "amsc" / "dune" / "sibling.txt").read_text() == "remote sibling, must survive"
    assert not (mock.root / "amsc" / "dune" / "target" / "dirlink").exists()
    assert not (mock.root / "amsc" / "dune" / "ancestor.txt").exists()


def _group_jwt(scope, groups, iss="https://cilogon.org/fermilab"):
    import time as _time
    from conftest import b64url
    payload = {"sub": "tester", "iss": iss, "scope": scope, "wlcg.groups": groups, "exp": int(_time.time()) + 3600}
    return b64url(json.dumps({"alg": "RS256"}).encode()) + "." + b64url(json.dumps(payload).encode()) + ".c2ln"


@pytest.mark.skipif(not hasattr(os, "getuid"), reason="POSIX uid naming")
def test_discovered_token_must_match_issuer(run, tmp_path):
    # Issue #5: another issuer's cache with the same role name satisfies
    # neither the (amsc, duneread) cache lookup nor the storage-scope fallback.
    tokens = tmp_path / "tokens"
    tokens.mkdir(exist_ok=True)
    other = tokens / ("fdp_bt_u%d_other_duneread" % os.getuid())
    other.write_text(_group_jwt("storage.read:/ storage.modify:/", ["/other/duneread"], "https://other.invalid") + "\n")
    r = run("fdp-token", "get", "--role", "duneread", token=False)
    assert r.returncode == 4 and "htgettoken" in r.stderr, r.stdout + r.stderr   # acquisition attempted
    choice = json.loads(run("fdp-token", "which", "--json", "/amsc/dune/file", token=False).stdout)
    assert choice["reason"] in ("missing", "fetch") and choice["token"] is None, choice
    # scan still lists it, with its issuer
    found = json.loads(run("fdp-token", "scan", "--json", token=False).stdout)
    assert [t["issuer_alias"] for t in found] == ["other"]
    # a plain htgettoken file of the configured issuer is still reused
    plain = tokens / ("bt_u%d" % os.getuid())
    plain.write_text(_group_jwt("storage.read:/dune", ["/amsc/duneread", "/amsc"]) + "\n")
    choice = json.loads(run("fdp-token", "which", "--json", "/amsc/dune/file", token=False).stdout)
    assert choice["token"]["source"] == str(plain) and choice["token"]["issuer_alias"] == "amsc", choice


def test_honor_env_false_ignores_bearer_token_file(run, tmp_path):
    # Issue #6: with token.honor_env=false, $BEARER_TOKEN_FILE is not a
    # candidate for the mapped-role or the scope fallback.
    envtok = tmp_path / "envtoken"
    envtok.write_text(_group_jwt("storage.read:/dune", ["/amsc/duneread"]) + "\n")
    alt = tmp_path / "alttoken"   # alternate role whose scope covers the path
    alt.write_text(_group_jwt("storage.read:/dune", ["/amsc/dunepro"]) + "\n")
    for f in (envtok, alt):
        e = {"BEARER_TOKEN_FILE": str(f)}
        r = run("fdp-token", "which", "--json", "/amsc/dune/file", "--set", "token.honor_env=false",
                token=False, extra_env=e)
        choice = json.loads(r.stdout)
        assert choice["reason"] in ("missing", "fetch") and choice["token"] is None, (f, choice)
        # honoured by default: the environment token overrides
        choice = json.loads(run("fdp-token", "which", "--json", "/amsc/dune/file", token=False, extra_env=e).stdout)
        assert choice["reason"] == "override" and choice["token"]["source"] == str(f)


def test_tokens_only_sent_to_configured_endpoint(run, mock):
    # Review H1: a URL naming another server (here: same mock, other host
    # name, so another origin) is accessed anonymously; --server makes it the
    # configured endpoint again.
    other = mock.url.replace("127.0.0.1", "localhost")
    mock.state.requests.clear()
    r = run("fdp-ls", other + "/amsc/dune")
    assert r.returncode == 4, r.stdout + r.stderr          # private area, no token sent
    assert mock.state.requests and not any(auth for _, _, auth in mock.state.requests), mock.state.requests
    mock.state.requests.clear()
    r = run("fdp-ls", "--server", other, other + "/amsc/dune")
    assert r.returncode == 0, r.stderr
    assert any(auth for _, _, auth in mock.state.requests)
    # the configured endpoint itself still gets the token
    assert run("fdp-ls", mock.url + "/amsc/dune").returncode == 0


def test_verbose_trace_redacts_credentials(run):
    from conftest import make_jwt
    tok = make_jwt()
    r = run("fdp-ls", "--set", "transfer.verbose=true", "/amsc/dune", token=False, extra_env={"BEARER_TOKEN": tok})
    assert r.returncode == 0, r.stderr
    assert "> Authorization: <redacted>" in r.stderr and tok not in r.stderr and tok.split(".")[1] not in r.stderr


def test_rm_without_answer_removes_nothing_and_fails(run, mock):
    # Review M3: end of input is not "no"; a script must not see success.
    r = run("fdp-rm", "/amsc/dune/private.dat", input="")
    assert r.returncode == 10 and "no answer" in r.stderr, (r.returncode, r.stderr)
    assert (mock.root / "amsc" / "dune" / "private.dat").exists()


@pytest.mark.skipif(not hasattr(os, "getuid"), reason="POSIX")
def test_symlinked_role_cache_is_not_trusted(run, tmp_path):
    # Review M1: the role's own cache file must be a regular file owned by
    # the user, not a symlink (it can live in /tmp).
    tokens = tmp_path / "tokens"
    tokens.mkdir(exist_ok=True)
    planted = tmp_path / "planted"
    planted.write_text(_group_jwt("storage.read:/dune storage.modify:/dune", ["/amsc/dunewrite"]) + "\n")
    os.symlink(str(planted), tokens / ("fdp_bt_u%d_amsc_dunewrite" % os.getuid()))
    choice = json.loads(run("fdp-token", "which", "-w", "--json", "/amsc/dune/x", token=False).stdout)
    assert choice["token"] is None and choice["reason"] in ("missing", "fetch"), choice


@pytest.mark.skipif(sys.platform == "win32", reason="shell script stand-in for htgettoken")
def test_forced_refresh_keeps_token_until_htgettoken_succeeds(run, tmp_path):
    # Review M2: --force used to delete the cached token before htgettoken
    # ran; a failed renewal left no token at all.
    fake = tmp_path / "htgettoken"
    fake.write_text('#!/bin/sh\n'
                    'out=""; while [ $# -gt 0 ]; do [ "$1" = "-o" ] && out="$2"; shift; done\n'
                    '[ -n "$FAKE_FAIL" ] && { echo "vault token expired" >&2; exit 1; }\n'
                    'printf "%s\\n" "$FAKE_TOKEN" > "$out"\n')
    fake.chmod(0o755)
    old = _group_jwt("storage.read:/dune", ["/amsc/duneread"])
    new = _group_jwt("storage.read:/dune storage.create:/dune", ["/amsc/duneread"])
    path = run("fdp-token", "path", "--role", "duneread", token=False).stdout.strip()
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(old + "\n")
    e = {"FDP_TOKEN_HTGETTOKEN": str(fake), "FAKE_FAIL": "1"}
    r = run("fdp-token", "get", "--role", "duneread", "--force", "--no-browser", token=False, extra_env=e)
    assert r.returncode == 4, r.stdout + r.stderr
    assert open(path).read().strip() == old and not os.path.exists(path + ".new")
    e = {"FDP_TOKEN_HTGETTOKEN": str(fake), "FAKE_TOKEN": new}
    r = run("fdp-token", "get", "--role", "duneread", "--force", "--no-browser", token=False, extra_env=e)
    assert r.returncode == 0, r.stdout + r.stderr
    assert open(path).read().strip() == new and not os.path.exists(path + ".new")


def test_get_continues_past_a_missing_source(run, tmp_path):
    # Review: one missing source aborted the whole get with no items.
    r = run("fdp-get", "--json", "/amsc/public/dune/nothere", "/amsc/public/dune/hello.txt", tmp_path / "out/",
            token=False)
    assert r.returncode == 12, r.stderr                       # partial
    items = {i["source"]: i for i in json.loads(r.stdout)["items"]}
    assert items["/amsc/public/dune/nothere"]["status"] == "failed"
    assert items["/amsc/public/dune/hello.txt"]["status"] == "done"
    assert (tmp_path / "out" / "hello.txt").read_text() == "hello world\n"


@pytest.mark.skipif(sys.platform == "win32", reason="symlinks")
def test_put_recursive_reports_dangling_symlink(run, tmp_path, mock):
    src = tmp_path / "dsrc"
    src.mkdir()
    (src / "ok.txt").write_text("ok")
    os.symlink(str(tmp_path / "gone"), src / "dangling")
    r = run("fdp-put", "--dry-run", "--json", "-R", src, "/amsc/dune/t2")
    items = json.loads(r.stdout)["items"]
    assert [i["destination"] for i in items if i["status"] == "planned"] == ["/amsc/dune/t2/ok.txt"]
    assert any(i["status"] == "skipped" and "dangling" in i["error"] for i in items), items


def test_token_list_json_is_valid_with_quotes(run):
    r = run("fdp-token", "list", "--json", "--set", 'roles.odd.read=we"ird\\role', token=False)
    assert r.returncode == 0, r.stderr
    rows = json.loads(r.stdout)
    assert any(x["role"] == 'we"ird\\role' and x["project"] == "odd" for x in rows)


def test_remote_generate_skips_hidden_and_metadata_like_local(run, mock):
    d = mock.root / "amsc" / "dune" / "gen"
    (d / "metadata").mkdir(parents=True)
    (d / "f.h5").write_bytes(b"f")
    (d / ".hidden.h5").write_bytes(b"h")
    (d / "metadata" / "m.h5").write_bytes(b"m")
    r = run("fdp-meta", "generate", "--data-directory", "/amsc/dune/gen", "--namespace", "dune_x", "--dataset", "g",
            "--no-sha256")
    assert r.returncode == 0, r.stderr
    assert [f["name"] for f in json.loads(r.stdout)] == ["f.h5"]


def _make_tree(mock):
    base = mock.root / "amsc" / "public" / "dune"
    (base / "sub" / "deep").mkdir(parents=True)
    (base / "sub" / "a.txt").write_bytes(b"a" * 10)
    (base / "sub" / "deep" / "b.txt").write_bytes(b"b" * 100)
    (base / ".hidden").mkdir()
    (base / ".hidden" / "x").write_bytes(b"x")
    (base / "zz.txt").write_bytes(b"z")
    return base


def test_tree_layout_and_options(run, mock):
    _make_tree(mock)
    r = run("fdp-tree", "--charset", "ascii", "/amsc/public/dune", token=False)
    assert r.returncode == 0, r.stderr
    assert r.stdout == ("/amsc/public/dune/\n"
                        "|-- hello.txt\n"
                        "|-- sub/\n"
                        "|   |-- a.txt\n"
                        "|   `-- deep/\n"
                        "|       `-- b.txt\n"
                        "`-- zz.txt\n"
                        "\n2 directories, 4 files\n")
    r = run("fdp-tree", "--charset", "utf8", "-a", "--dirsfirst", "--noreport", "/amsc/public/dune", token=False)
    lines = r.stdout.splitlines()
    assert lines[1] == "\u251c\u2500\u2500 .hidden/" and lines[3] == "\u251c\u2500\u2500 sub/"
    assert lines[-1] == "\u2514\u2500\u2500 zz.txt"
    r = run("fdp-tree", "--charset", "ascii", "-d", "/amsc/public/dune", token=False)
    assert r.stdout.splitlines()[1:] == ["`-- sub/", "    `-- deep/", "", "2 directories"]
    # -L 1 lists only the top directory; --du marks sizes that are lower bounds
    r = run("fdp-tree", "--charset", "ascii", "-L", "1", "--du", "/amsc/public/dune", token=False)
    assert "[            -]  sub/" in r.stdout and "4 files" not in r.stdout
    r = run("fdp-tree", "--charset", "ascii", "-L", "2", "--du", "/amsc/public/dune", token=False)
    assert "[          10+]  sub/" in r.stdout
    r = run("fdp-tree", "--charset", "ascii", "--du", "-f", "/amsc/public/dune", token=False)
    assert "[          110]  /amsc/public/dune/sub/" in r.stdout
    assert r.stdout.rstrip().endswith("2 directories, 4 files, 123 bytes")
    assert run("fdp-tree", "-L", "0", "/amsc/public/dune", token=False).returncode == 2


def test_tree_json(run, mock):
    _make_tree(mock)
    r = run("fdp-tree", "--json", "--du", "/amsc/public/dune", token=False)
    t = json.loads(r.stdout)
    assert t["path"] == "/amsc/public/dune" and t["du"] == 123
    assert t["report"] == {"directories": 2, "files": 4, "bytes": 123}
    sub = [c for c in t["contents"] if c["name"] == "sub"][0]
    assert [c["name"] for c in sub["contents"]] == ["a.txt", "deep"]
    assert sub["contents"][1]["contents"][0]["size"] == 100
    t = json.loads(run("fdp-tree", "--json", "-L", "1", "/amsc/public/dune", token=False).stdout)
    assert [c for c in t["contents"] if c["name"] == "sub"][0]["listed"] is False
    two = json.loads(run("fdp-tree", "--json", "/amsc/public/dune/sub", "/amsc/dune", ).stdout)
    assert [x["path"] for x in two] == ["/amsc/public/dune/sub", "/amsc/dune"]


def test_tree_unreadable_subdirectory(run, mock):
    _make_tree(mock)
    mock.state.deny_propfind.add("/amsc/public/dune/sub")
    r = run("fdp-tree", "--charset", "ascii", "/amsc/public/dune", token=False)
    assert r.returncode == 12, r.stderr          # Partial
    assert "sub/  [error opening dir:" in r.stdout
    assert "1 unreadable" in r.stdout
    t = json.loads(run("fdp-tree", "--json", "/amsc/public/dune", token=False).stdout)
    assert "error" in [c for c in t["contents"] if c["name"] == "sub"][0]
    r = run("fdp-tree", "/amsc/public/nope", token=False)
    assert r.returncode == 5 and "directories" not in r.stdout


def test_tree_defaults_to_fdp_cd_directory(run, mock):
    _make_tree(mock)
    assert run("fdp-cd", "public/dune/sub", token=False).returncode == 0
    r = run("fdp-tree", "--charset", "ascii", "--noreport", token=False)
    assert r.stdout.splitlines() == ["/amsc/public/dune/sub/", "|-- a.txt", "`-- deep/", "    `-- b.txt"]


def test_cp_requires_destination(run, tmp_path, mock):
    src = tmp_path / "c.bin"
    src.write_bytes(os.urandom(2048))
    r = run("fdp-cp", src)
    assert r.returncode == 2 and "missing DEST" in r.stderr
    assert run("fdp-cp").returncode == 2
    # one SOURCE: DEST is the file name (cp rules)
    r = run("fdp-cp", "-v", src, "/amsc/dune/renamed.bin")
    assert r.returncode == 0, r.stderr
    assert (mock.root / "amsc" / "dune" / "renamed.bin").read_bytes() == src.read_bytes()
    assert run("fdp-cp", src, "/amsc/dune/renamed.bin").returncode == 6
    # several SOURCEs: DEST is a directory, created as needed
    other = tmp_path / "d.bin"
    other.write_bytes(b"d")
    r = run("fdp-cp", src, other, "/amsc/dune/many")
    assert r.returncode == 0, r.stderr
    assert sorted(p.name for p in (mock.root / "amsc" / "dune" / "many").iterdir()) == ["c.bin", "d.bin"]
    # -R and a relative DEST under the fdp-cd directory
    tree = tmp_path / "t"
    (tree / "in").mkdir(parents=True)
    (tree / "in" / "f").write_bytes(b"f")
    assert run("fdp-cd", "dune").returncode == 0
    r = run("fdp-cp", "-R", tree, "copied/")
    assert r.returncode == 0, r.stderr
    assert (mock.root / "amsc" / "dune" / "copied" / "t" / "in" / "f").read_bytes() == b"f"


_FAKE_VAULT = r'''
import base64, json, os, sys, time
# htgettoken stand-in with vault's behaviour: one cached access token per
# role, returned while it has at least --minsecs left, else a new one with
# the full LIFETIME.  Every call is logged as "minsecs issued|cached".
LIFETIME = 10800
args = sys.argv[1:]
out = args[args.index("-o") + 1]
role = args[args.index("-r") + 1]
minsecs = int([a for a in args if a.startswith("--minsecs=")][0].split("=", 1)[1])
state = os.path.join(os.environ["FAKE_VAULT_DIR"], role + ".json")
now = int(time.time())
tok = json.load(open(state)) if os.path.exists(state) else None
if tok is None or tok["exp"] - now < minsecs:
    tok = {"sub": "tester", "iss": "https://cilogon.org/fermilab", "scope": "storage.read:/dune",
           "wlcg.groups": ["/amsc/" + role], "iat": now, "exp": now + LIFETIME}
    json.dump(tok, open(state, "w"))
    how = "issued"
else:
    how = "cached"
with open(os.environ["FAKE_VAULT_LOG"], "a") as f:
    f.write("%d %s\n" % (minsecs, how))
b = lambda d: base64.urlsafe_b64encode(json.dumps(d).encode()).rstrip(b"=").decode()
open(out, "w").write(b({"alg": "RS256"}) + "." + b(tok) + ".c2ln\n")
'''


def test_force_gets_a_newly_issued_full_lifetime_token(run, tmp_path):
    # GUI Renew / fdp-token get --force: vault returns its cached access
    # token while it has more than --minsecs left, so --force must ask for
    # minsecs = lifetime - 60 to get a new one (D51).
    import sys, time
    fake = tmp_path / ("htgettoken.py" if os.name == "nt" else "htgettoken")
    fake.write_text("#!%s\n%s" % (sys.executable, _FAKE_VAULT))
    fake.chmod(0o755)
    vault = tmp_path / "vault"
    vault.mkdir()
    log = tmp_path / "vault.log"
    e = {"FDP_TOKEN_HTGETTOKEN": str(fake), "FAKE_VAULT_DIR": str(vault), "FAKE_VAULT_LOG": str(log)}

    def calls():
        return log.read_text().split("\n")[:-1] if log.exists() else []

    def left():
        r = run("fdp-token", "show", "--role", "duneread", "--json", token=False, extra_env=e)
        assert r.returncode == 0, r.stderr
        t = json.loads(r.stdout)
        return t["exp"] - int(time.time()), t["iat"]

    # vault already holds a token issued an hour ago (another machine)
    now = int(time.time())
    json.dump({"sub": "tester", "iss": "https://cilogon.org/fermilab", "scope": "storage.read:/dune",
               "wlcg.groups": ["/amsc/duneread"], "iat": now - 3600, "exp": now + 7200},
              open(vault / "duneread.json", "w"))
    # plain get: the cached vault token (2 h left) is good enough
    r = run("fdp-token", "get", "--no-browser", "--role", "duneread", token=False, extra_env=e)
    assert r.returncode == 0, r.stderr
    assert calls() == ["360 cached"]
    assert left()[0] < 7300
    # --force with that token cached locally: one run, minsecs from its lifetime
    r = run("fdp-token", "get", "--force", "--no-browser", "--role", "duneread", token=False, extra_env=e)
    assert r.returncode == 0, r.stderr
    assert calls()[1:] == ["10740 issued"]
    secs, iat = left()
    assert secs > 10700 and iat >= now
    # --force with nothing cached locally and an aged vault token: the first
    # answer teaches the lifetime, one retry gets a new token
    json.dump({"sub": "tester", "iss": "https://cilogon.org/fermilab", "scope": "storage.read:/dune",
               "wlcg.groups": ["/amsc/duneread"], "iat": now - 3600, "exp": now + 7200},
              open(vault / "duneread.json", "w"))
    assert run("fdp-token", "destroy", "--role", "duneread", token=False, extra_env=e).returncode == 0
    r = run("fdp-token", "get", "--force", "--no-browser", "--role", "duneread", token=False, extra_env=e)
    assert r.returncode == 0, r.stderr
    assert calls()[2:] == ["360 cached", "10740 issued"]
    assert left()[0] > 10700
    # refresh behaves like get --force (the token is seconds old, so vault's
    # copy still has more than 10740 s and is returned)
    r = run("fdp-token", "refresh", "--role", "duneread", token=False, extra_env=e)
    assert r.returncode == 0, r.stderr
    assert [c.split()[0] for c in calls()[4:]] == ["10740"]


@pytest.mark.skipif(sys.platform == "win32", reason="shell script stand-in for htgettoken")
def test_role_issuers_reach_htgettoken(run, tmp_path):
    # Per-project issuers: amsc:novaread (FDP role) and nova:novaread (an
    # experiment issuer's role of the same name) are separate tokens; the
    # issuer that reaches htgettoken -i comes from roles.<project>.issuer,
    # ISSUER:ROLE, or "--role R -i I".
    log = tmp_path / "htg.args"
    fake = tmp_path / "htgettoken"
    fake.write_text('#!/bin/sh\necho "$@" >> %s\n'
                    'out=""; while [ $# -gt 0 ]; do [ "$1" = "-o" ] && out="$2"; shift; done\n'
                    'printf "%%s\\n" "$FAKE_TOKEN" > "$out"\n' % log)
    fake.chmod(0o755)
    e = {"FDP_TOKEN_HTGETTOKEN": str(fake), "FAKE_TOKEN": _group_jwt("storage.read:/amsc/nova", ["/amsc/novaread"])}

    def last_args():
        return log.read_text().splitlines()[-1].split()

    def issuer_role(args):
        return args[args.index("-i") + 1], args[args.index("-r") + 1]

    assert run("fdp-token", "get", "--role", "novaread", "--no-browser", token=False, extra_env=e).returncode == 0
    assert issuer_role(last_args()) == ("amsc", "novaread")
    assert last_args()[last_args().index("-o") + 1].endswith("_amsc_novaread")
    assert run("fdp-token", "get", "--role", "nova:novaread", "--no-browser", token=False, extra_env=e).returncode == 0
    assert issuer_role(last_args()) == ("nova", "novaread")
    assert last_args()[last_args().index("-o") + 1].endswith("_nova_novaread")
    assert run("fdp-token", "get", "--role", "mu2eread", "-i", "mu2e", "--no-browser", token=False,
               extra_env=e).returncode == 0
    assert issuer_role(last_args()) == ("mu2e", "mu2eread")
    e2 = dict(e, FDP_ROLES_NOVA_ISSUER="nova")
    assert run("fdp-token", "get", "--for", "/amsc/nova/x", "-w", "--no-browser", token=False,
               extra_env=e2).returncode == 0
    assert issuer_role(last_args()) == ("nova", "novawrite")


def test_role_issuers_in_listings(run):
    r = run("fdp-token", "list", "--set", "roles.nova.issuer=amsc", "--set", "roles.novaexp.read=novaread",
            "--set", "roles.novaexp.issuer=nova", token=False)
    assert r.returncode == 0, r.stderr
    assert "ISSUER" in r.stdout.splitlines()[0]
    rows = {(l.split()[0], l.split()[1]): l.split()[2:4] for l in r.stdout.splitlines()[1:] if l.strip()}
    assert rows[("nova", "read")] == ["amsc", "novaread"]
    assert rows[("novaexp", "read")] == ["nova", "novaread"]
    js = json.loads(run("fdp-token", "list", "--json", "--set", "roles.novaexp.issuer=nova", token=False).stdout)
    assert any(x["project"] == "novaexp" and x["ref"] == "nova:novaexpread" for x in js)
    # A bare role configured under two issuers is ambiguous.
    r = run("fdp-token", "path", "--role", "novaread", "--set", "roles.novaexp.read=novaread",
            "--set", "roles.novaexp.issuer=nova", token=False)
    assert r.returncode != 0 and "amsc:novaread" in r.stderr and "nova:novaread" in r.stderr, r.stderr
    w = json.loads(run("fdp-token", "which", "--json", "/amsc/nova/f", "--set", "roles.nova.issuer=nova",
                       token=False).stdout)
    assert w["issuer"] == "nova" and w["ref"] == "nova:novaread", w
    roles = run("fdp-ls", "--complete-roles", token=False).stdout.split()
    assert "amsc:novaread" in roles and "novaread" in roles
    assert run("fdp-ls", "--complete-keys", token=False).returncode == 0
