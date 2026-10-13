"""fdptools (pybind11) against the mock dCache/MetaCat servers."""

import json
import os
import sys
import threading
import zlib

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
for cand in (os.environ.get("FDP_PYTHONPATH", ""), os.path.join(ROOT, "build", "python"),
             os.path.join(ROOT, "build-dbg", "python")):
    if cand and os.path.isdir(os.path.join(cand, "fdptools")):
        sys.path.insert(0, cand)
        break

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
