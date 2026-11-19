"""fdptools (pybind11) against the mock dCache/MetaCat servers."""

import json
import os
import sys
import threading
import zlib

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
# $FDP_PYTHONPATH (set by ctest) names the build under test: it must hold the
# package, with no fallback to another build tree.  Without it, the first
# local build that has one is used.  A package that exists but does not
# import (missing libfdp, wrong RPATH, ABI mismatch) is a failure, not a skip.
_explicit = os.environ.get("FDP_PYTHONPATH", "")
_found = None
if _explicit:
    if not os.path.isdir(os.path.join(_explicit, "fdptools")):
        raise RuntimeError("FDP_PYTHONPATH=%s has no fdptools package" % _explicit)
    _found = _explicit
else:
    for cand in (os.path.join(ROOT, "build", "python"), os.path.join(ROOT, "build-dbg", "python")):
        if os.path.isdir(os.path.join(cand, "fdptools")):
            _found = cand
            break
if _found:
    sys.path.insert(0, _found)
    import fdptools  # noqa: E402  (fails loudly if the extension is broken)
    # An editable install (scikit-build-core's meta-path finder) outranks
    # sys.path and would silently test a stale extension.
    _native_file = os.path.realpath(fdptools._native.__file__)
    if not _native_file.startswith(os.path.realpath(_found) + os.sep):
        raise RuntimeError("fdptools._native comes from %s, not the build under test %s "
                           "(pip uninstall fdptools?)" % (_native_file, _found))
else:
    fdptools = pytest.importorskip("fdptools")


@pytest.fixture
def fdp(env, monkeypatch):
    from conftest import make_jwt
    for k, v in env.items():
        monkeypatch.setenv(k, v)
    monkeypatch.setenv("BEARER_TOKEN", make_jwt())
    return fdptools.FDP(interactive=False)


def test_version_and_config(fdp):
    assert fdptools.__version__
    assert fdp.config.get("token.issuer") == "amsc"
    assert fdp.role_for("/amsc/dune/x", write=True) == "dunewrite"
    assert fdp.role_for("/amsc/public/x") == ""
    c = fdptools.Config()
    with pytest.raises(fdptools.FDPError) as ei:
        c.set("bogus", "1")
    assert fdptools.error_code(ei.value) == 3


def test_ls_stat_read(fdp):
    names = [e.name for e in fdp.ls("/amsc/public/dune")]
    assert names == ["hello.txt"]
    e = fdp.stat("/amsc/public/dune/hello.txt")
    assert e.size == 12 and not e.is_dir
    assert e.checksums["adler32"] == "%08x" % zlib.adler32(b"hello world\n")
    assert fdp.read_bytes("/amsc/public/dune/hello.txt") == b"hello world\n"
    with pytest.raises(fdptools.FDPError) as ei:
        fdp.stat("/amsc/public/nope")
    assert fdptools.error_code(ei.value) == 5


def test_walk(fdp, mock):
    base = mock.root / "amsc" / "public" / "dune"
    (base / "s" / "t").mkdir(parents=True)
    (base / "s" / "t" / "f").write_bytes(b"f")
    entries, errors = fdp.walk("/amsc/public/dune")
    assert [e.path for e in entries] == ["/amsc/public/dune/hello.txt", "/amsc/public/dune/s",
                                         "/amsc/public/dune/s/t", "/amsc/public/dune/s/t/f"]
    assert errors == {}
    entries, _ = fdp.walk("/amsc/public/dune", max_depth=2)
    assert [e.name for e in entries] == ["hello.txt", "s", "t"]
    mock.state.deny_propfind.add("/amsc/public/dune/s")
    entries, errors = fdp.walk("/amsc/public/dune")
    assert list(errors) == ["/amsc/public/dune/s"] and len(entries) == 2


def test_get_put_with_progress(fdp, tmp_path, mock):
    seen = []
    src = tmp_path / "big.bin"
    src.write_bytes(os.urandom(2 << 20))
    r = fdp.put([str(src)], "/amsc/dune/py/", progress=lambda p: seen.append(p.bytes_done) or True)
    assert r.failed == 0 and r.done == 1, [i.error for i in r.items]
    assert r.items[0].checksum.startswith("adler32:")
    assert seen and max(seen) == 2 << 20
    r = fdp.get("/amsc/dune/py/big.bin", tmp_path / "back.bin")
    assert r.done == 1
    assert (tmp_path / "back.bin").read_bytes() == src.read_bytes()


def test_progress_cancel(fdp, tmp_path):
    src = tmp_path / "c.bin"
    src.write_bytes(os.urandom(4 << 20))
    r = fdp.put([str(src)], "/amsc/dune/cancel/", progress=lambda p: False)
    assert r.failed == 1 and "cancel" in r.items[0].error


def test_gil_released_during_transfer(fdp, tmp_path):
    # A Python thread keeps running while a transfer is in progress.
    ticks = []
    stop = threading.Event()

    def ticker():
        while not stop.is_set():
            ticks.append(1)
            stop.wait(0.001)

    t = threading.Thread(target=ticker)
    t.start()
    src = tmp_path / "g.bin"
    src.write_bytes(os.urandom(1 << 20))
    fdp.put([str(src)], "/amsc/dune/gil/")
    stop.set()
    t.join()
    assert len(ticks) > 1


def test_metacat_roundtrip(fdp, tmp_path):
    d = tmp_path / "ds"
    d.mkdir()
    (d / "x.h5").write_bytes(b"x")
    gen = fdp.metacat.generate(str(d), "pyns", "pyds", remote_path="/amsc/dune/ds")
    assert gen["count"] == 1 and gen["files"][0]["metadata"]["fn.path"] == "/amsc/dune/ds/x.h5"
    probs = fdp.metacat.validate("pyns", gen["files"])
    assert not [p for p in probs if p["fatal"]]
    assert fdp.metacat.session() is None
    s = fdp.metacat.login("pyuser")
    assert s["user"] == "pyuser"
    fdp.metacat.create_namespace("pyns")
    fdp.metacat.create_dataset("pyns:pyds", {"AmSC.common.type": "scientificWork"})
    out = fdp.metacat.declare_files("pyns:pyds", gen["files"])
    assert out[0]["name"] == "x.h5"
    assert [f["name"] for f in fdp.metacat.dataset_files("pyns:pyds")] == ["x.h5"]
    found = fdp.metacat.find_by_path("/amsc/dune/ds/x.h5")
    assert found and found[0]["namespace"] == "pyns"


def test_diagnostics(fdp):
    checks = {c["name"]: c for c in fdp.diagnostics("/amsc/dune/x")}
    assert checks["webdav"]["status"] == "ok"
    assert checks["htgettoken"]["status"] == "FAIL"     # /nonexistent in the test env


def test_diagnostics_do_not_disable_token_fetching(fdp, monkeypatch):
    # $BEARER_TOKEN is read when the client is created: make one without it.
    monkeypatch.delenv("BEARER_TOKEN")
    fdp = fdptools.FDP(interactive=False)
    fdp.diagnostics()
    with pytest.raises(fdptools.FDPError) as ei:
        fdp.ls("/amsc/dune")
    # still tries htgettoken (absent in the test env), not "cached tokens only"
    assert "htgettoken not found" in ei.value.args[0]


def test_reconfigure_during_transfers(fdp, tmp_path):
    src = tmp_path / "r.bin"
    src.write_bytes(os.urandom(1 << 20))
    errors = []

    def worker(i):
        try:
            r = fdp.put([str(src)], "/amsc/dune/rc%d/" % i)
            assert r.done == 1, [x.error for x in r.items]
        except Exception as e:   # noqa: BLE001
            errors.append(e)

    threads = [threading.Thread(target=worker, args=(i,)) for i in range(4)]
    for t in threads:
        t.start()
    for n in range(20):
        cfg = fdp.client.config
        cfg.set("transfer.parallel", str(1 + n % 4))
        fdp.client.reconfigure(cfg)
    for t in threads:
        t.join()
    assert not errors, errors


def test_generate_selection_touches_only_selected_files(fdp, mock):
    # Issue #7: a selected file is described on its own: an invalid or
    # unreadable sibling does not block it and siblings are not read.
    d = mock.root / "amsc" / "dune" / "sel"
    (d / "sub").mkdir(parents=True)
    (d / "good.h5").write_bytes(b"good")
    (d / "bad name.h5").write_bytes(b"bad")
    (d / "big.h5").write_bytes(b"x" * 100000)
    (d / "locked.h5").write_bytes(b"locked")
    (d / "sub" / "s.h5").write_bytes(b"s")
    os.chmod(d / "locked.h5", 0)
    try:
        mock.state.requests.clear()
        r = fdp.metacat.generate_selection(["/amsc/dune/sel/good.h5"], "dune_x", "ds")
        assert r["bad"] == [] and [f["name"] for f in r["files"]] == ["good.h5"]
        assert r["files"][0]["metadata"]["fn.path"] == "/amsc/dune/sel/good.h5"
        assert r["files"][0]["checksums"]["sha256"]
        reads = {p for m, p, _ in mock.state.requests if m == "GET"}   # door + pool request per read
        assert reads == {"/amsc/dune/sel/good.h5"}, reads
        # the whole directory still checks every name
        r = fdp.metacat.generate_selection(["/amsc/dune/sel/sub/s.h5", "/amsc/dune/sel/good.h5"], "dune_x", "ds",
                                           sha256=False)
        assert sorted(f["name"] for f in r["files"]) == ["good.h5", "s.h5"]
        # repeats and overlaps are described once: the directory covers its files and subdirectory
        r = fdp.metacat.generate_selection(["/amsc/dune/sel/sub", "/amsc/dune/sel/sub/s.h5", "/amsc/dune/sel/sub/",
                                            "/amsc/dune/sel/sub/s.h5"], "dune_x", "ds", sha256=False)
        assert [f["metadata"]["fn.path"] for f in r["files"]] == ["/amsc/dune/sel/sub/s.h5"]
        os.chmod(d / "locked.h5", 0o644)   # the mock's PROPFIND checksums every entry
        r = fdp.metacat.generate_selection(["/amsc/dune/sel", "/amsc/dune/sel/good.h5"], "dune_x", "ds",
                                           sha256=False)
        assert "bad name.h5" in r["bad"] and r["files"] == []
    finally:
        os.chmod(d / "locked.h5", 0o644)


def test_generate_selection_nsubdirs_for_selected_files(fdp, mock):
    # Review finding (0.13.0): selected files were named by file name only,
    # so --nsubdirs could not separate same-named files in different directories.
    for r in ("r1", "r2"):
        d = mock.root / "amsc" / "dune" / "runs" / r
        d.mkdir(parents=True)
        (d / "x.root").write_bytes(r.encode())
    sel = ["/amsc/dune/runs/r1/x.root", "/amsc/dune/runs/r2/x.root"]
    with pytest.raises(fdptools.FDPError) as ei:
        fdp.metacat.generate_selection(sel, "dune_x", "ds", sha256=False)
    assert "duplicate MetaCat name 'x.root'" in str(ei.value)
    r = fdp.metacat.generate_selection(sel, "dune_x", "ds", sha256=False, nsubdirs=1)
    assert sorted(f["name"] for f in r["files"]) == ["r1/x.root", "r2/x.root"]
    assert sorted(f["metadata"]["fn.path"] for f in r["files"]) == sel
    # same names as when the files are found by listing their parent directory
    r = fdp.metacat.generate_selection(["/amsc/dune/runs"], "dune_x", "ds", sha256=False, nsubdirs=1)
    assert sorted(f["name"] for f in r["files"]) == ["r1/x.root", "r2/x.root"]
    # default: the file name, sha256 still read from the right server
    r = fdp.metacat.generate_selection(["/amsc/dune/runs/r1/x.root"], "dune_x", "ds")
    assert [f["name"] for f in r["files"]] == ["x.root"] and r["files"][0]["checksums"]["sha256"]


@pytest.mark.skipif(sys.platform == "win32", reason="shell script stand-in for htgettoken")
def test_reconfigure_keeps_login_mode(env, monkeypatch, tmp_path):
    # Review: Client.reconfigure built a TokenManager with default (interactive)
    # login mode, so FDP(interactive=False) could start browser logins after it.
    log = tmp_path / "htg.args"
    fake = tmp_path / "htgettoken"
    fake.write_text('#!/bin/sh\necho "$@" >> %s\nexit 1\n' % log)
    fake.chmod(0o755)
    for k, v in env.items():
        monkeypatch.setenv(k, v)
    monkeypatch.delenv("BEARER_TOKEN", raising=False)
    f = fdptools.FDP(interactive=False)
    cfg = fdptools.Config.load(env["FDP_CONFIG"], os.devnull)
    cfg.set("token.htgettoken", str(fake))
    f.reconfigure(cfg)
    with pytest.raises(fdptools.FDPError):
        f.ls("/amsc/dune")
    assert "--nooidc" in log.read_text(), log.read_text()


def test_role_issuers(fdp):
    from fdptools._native import Access, TokenSpec
    cfg = fdp.client.config
    cfg.set("roles.nova.issuer", "nova")
    assert cfg.roles_for("nova").issuer == "nova" and cfg.roles_for("dune").issuer == "amsc"
    fdp.reconfigure(cfg)
    tm = fdp.client.tokens()
    assert str(tm.spec("novaread")) == "nova:novaread"
    assert str(tm.spec("amsc:novaread")) == "amsc:novaread"
    assert tm.spec_for("/amsc/nova/x", Access.WRITE) == TokenSpec("nova", "novawrite")
    assert tm.issuers() == ["amsc", "nova"]
    ch = fdp.token_for("/amsc/nova/x")
    assert ch.issuer == "nova" and ch.ref == "nova:novaread"
    assert tm.token_file("nova:novaread") != tm.token_file("amsc:novaread")
