"""Live tests against the production Fermi Data Platform (run with --live).

Anonymous tests always run under --live.  Authenticated tests use cached role
tokens only (never start a login) and skip when none is cached:

    build/fdp-token get --role duneread
    build/fdp-token get --role dunewrite
    FDP_LIVE_SCRATCH=/amsc/dune/scratch/$USER pytest tests/python --live --bindir build

FDP_LIVE_SCRATCH enables the write tests (mkdir/put/stat/get/rm in that directory).
"""

import json
import os
import subprocess
import uuid
import zlib

import pytest

pytestmark = pytest.mark.live
PUBLIC_FILE = "/amsc/public/treasure/aoj/data/RunG_batch0.h5"


@pytest.fixture
def live(bindir, tmp_path):
    env = {k: v for k, v in os.environ.items() if k not in ("FDP_CONFIG", "FDP_STORAGE_CWD")}
    env.setdefault("FDP_ENV_FILE", os.devnull)
    env["FDP_SESSION"] = "pytest-live"   # ignore the user's fdp-cd directory

    def _run(tool, *args, check=False):
        r = subprocess.run([os.path.join(bindir, tool), "--no-browser", *map(str, args)], env=env,
                           cwd=str(tmp_path), capture_output=True, text=True, timeout=600)
        if check:
            assert r.returncode == 0, r.stderr
        return r
    return _run


def cached(live, role):
    r = live("fdp-token", "show", "--role", role, "--json")
    return r.returncode == 0


def test_public_listing_and_stat(live):
    r = live("fdp-ls", "--json", "/amsc/public/treasure/aoj/data", check=True)
    names = [e["name"] for e in json.loads(r.stdout)]
    assert "RunG_batch0.h5" in names
    r = live("fdp-stat", "--json", PUBLIC_FILE, check=True)
    e = json.loads(r.stdout)[0]
    assert e["size"] == 2379411451 and e["checksums"]["adler32"] == "be111976"


def test_public_download_verified(live, tmp_path):
    r = live("fdp-get", "-v", "/amsc/amsc.txt", tmp_path / "amsc.txt", check=True)
    data = (tmp_path / "amsc.txt").read_bytes()
    assert "adler32:%08x" % zlib.adler32(data) in r.stdout


def test_metacat_reads(live):
    assert live("fdp-meta", "version", check=True).stdout.strip()
    r = live("fdp-meta", "find", PUBLIC_FILE, check=True)
    rec = json.loads(r.stdout)[0]
    assert rec["namespace"] == "treasure" and rec["metadata"]["fn.path"] == PUBLIC_FILE


def test_amsc_data_api_health(live):
    assert "ok" in live("fdp-globus", "health", check=True).stdout


DUNE_FILE = "/amsc/dune/dune_testdataset/dune_1gbtestfile.20260507.1"


def test_xrootd_with_token(live):
    if not cached(live, "duneread"):
        pytest.skip("no cached duneread token (fdp-token get --role duneread)")
    r = live("fdp-stat", "--protocol", "xrootd", "-c", DUNE_FILE, check=True)
    assert "93b40001" in r.stdout
    # dCache confines a token to its scopes: a dune token cannot read /amsc/public over xrootd.
    r = live("fdp-stat", "--protocol", "xrootd", "--role", "duneread", PUBLIC_FILE)
    assert r.returncode == 4 and "scopes must cover the path" in r.stderr


def test_dune_listing(live):
    if not cached(live, "duneread"):
        pytest.skip("no cached duneread token")
    live("fdp-ls", "/amsc/dune", check=True)


def test_write_cycle(live, tmp_path):
    scratch = os.environ.get("FDP_LIVE_SCRATCH")
    if not scratch:
        pytest.skip("set FDP_LIVE_SCRATCH=/amsc/<project>/scratch/<user> to run write tests")
    d = "%s/fdp-live-%s" % (scratch.rstrip("/"), uuid.uuid4().hex[:8])
    src = tmp_path / "payload.bin"
    src.write_bytes(os.urandom(3 << 20))
    try:
        live("fdp-mkdir", "-p", d, check=True)
        r = live("fdp-put", "-v", src, d + "/", check=True)
        assert "adler32:%08x" % zlib.adler32(src.read_bytes()) in r.stdout
        assert live("fdp-put", src, d + "/").returncode == 6        # dCache: no overwrite
        live("fdp-put", "--replace", src, d + "/payload.bin", check=True)
        live("fdp-get", d + "/payload.bin", tmp_path / "back.bin", check=True)
        assert (tmp_path / "back.bin").read_bytes() == src.read_bytes()
        # the same through the xrootd door
        live("fdp-put", "--protocol", "xrootd", "-v", src, d + "/x/payload.bin", check=True)
        live("fdp-get", "--protocol", "xrootd", d + "/x/payload.bin", tmp_path / "back2.bin", check=True)
        assert (tmp_path / "back2.bin").read_bytes() == src.read_bytes()
    finally:
        live("fdp-rm", "-Rf", d)
