"""Shared pytest fixtures: tool locations, mock dCache, fake bearer tokens."""

import base64
import json
import os
import shutil
import subprocess
import sys
import time

import pytest

sys.path.insert(0, os.path.dirname(__file__))
from mock_dcache import MockDCache  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


def pytest_addoption(parser):
    parser.addoption("--bindir", default=os.environ.get("FDP_BINDIR", ""),
                     help="directory with the fdp-* executables (default: $FDP_BINDIR, build/, build-dbg/)")
    parser.addoption("--live", action="store_true", help="run tests marked 'live' against the real FDP")


def pytest_configure(config):
    config.addinivalue_line("markers", "live: talks to the real Fermi Data Platform (needs --live)")
    # The Python bindings under test are the ones built next to the CLIs.
    d = _find_bindir(config.getoption("--bindir"))
    if d:
        os.environ.setdefault("FDP_DLL_DIR", d)    # Windows: where fdp.dll lives
        # Visual Studio builds put binaries in <build>/<config>; the package is in <build>/python.
        for py in (os.path.join(d, "python"), os.path.join(os.path.dirname(d), "python")):
            if os.path.isdir(os.path.join(py, "fdptools")):
                os.environ.setdefault("FDP_PYTHONPATH", py)
                break


def pytest_collection_modifyitems(config, items):
    if config.getoption("--live"):
        return
    skip = pytest.mark.skip(reason="live test: run with --live")
    for item in items:
        if "live" in item.keywords:
            item.add_marker(skip)


def _find_bindir(opt):
    exe = "fdp-ls" + (".exe" if os.name == "nt" else "")
    if opt:
        # An explicit --bindir (or $FDP_BINDIR) is the build under test: no
        # fallback to another build tree with possibly stale binaries.
        for c in (opt, os.path.join(opt, "RelWithDebInfo"), os.path.join(opt, "Release"), os.path.join(opt, "Debug")):
            if os.path.exists(os.path.join(c, exe)):
                return os.path.abspath(c)
        raise pytest.UsageError("--bindir %s does not contain %s" % (opt, exe))
    candidates = []
    for d in ("build", "build-dbg", "build-release"):
        candidates += [os.path.join(ROOT, d)] + [os.path.join(ROOT, d, c) for c in ("RelWithDebInfo", "Release", "Debug")]
    for c in candidates:
        if c and os.path.exists(os.path.join(c, "fdp-ls" + (".exe" if os.name == "nt" else ""))):
            return os.path.abspath(c)
    return None


@pytest.fixture(scope="session")
def bindir(request):
    d = _find_bindir(request.config.getoption("--bindir"))
    if not d:
        pytest.skip("fdp-* executables not built (pass --bindir)")
    return d


def b64url(data):
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode()


def make_jwt(scope="storage.read:/ storage.create:/ storage.modify:/", lifetime=3600):
    header = b64url(json.dumps({"alg": "RS256", "typ": "JWT"}).encode())
    payload = b64url(json.dumps({"sub": "tester", "iss": "https://example/amsc", "scope": scope,
                                 "exp": int(time.time()) + lifetime, "iat": int(time.time())}).encode())
    return header + "." + payload + ".c2ln"


@pytest.fixture
def mock(tmp_path):
    root = tmp_path / "dcache"
    (root / "amsc" / "public" / "dune").mkdir(parents=True)
    (root / "amsc" / "dune").mkdir(parents=True)
    # write_bytes, not write_text: text mode turns the \n into \r\n on Windows,
    # which changes both the size and the adler32 the tests check for.
    (root / "amsc" / "public" / "dune" / "hello.txt").write_bytes(b"hello world\n")
    (root / "amsc" / "dune" / "private.dat").write_bytes(os.urandom(5000))
    with MockDCache(str(root)) as m:
        m.root = root
        yield m


@pytest.fixture
def env(mock, tmp_path):
    """Environment for running the CLIs against the mock server, isolated from user config."""
    cfg = tmp_path / "fdp.yaml"
    cfg.write_text("endpoints:\n  webdav: %s\n  xrootd: root://mock.invalid\n  metacat: %s/mc\n  metacat_auth: %s/mcauth\n"
                   % (mock.url, mock.url, mock.url))
    e = {k: v for k, v in os.environ.items() if not k.startswith("FDP_") and not k.startswith("BEARER_TOKEN")}
    e.update({
        "FDP_CONFIG": str(cfg),
        "FDP_ENV_FILE": os.devnull,
        "FDP_TOKEN_HTGETTOKEN": "/nonexistent/htgettoken",
        "FDP_TOKEN_DIR": str(tmp_path / "tokens"),
        "FDP_TRANSFER_RETRIES": "1",
        "FDP_METACAT_TOKEN_FILE": str(tmp_path / "metacat_token"),
        # fdp-cd state (user_config_dir()/cwd) must not come from the user's account.
        "XDG_CONFIG_HOME": str(tmp_path / "xdg"),
        "APPDATA": str(tmp_path / "appdata"),
        "XDG_RUNTIME_DIR": str(tmp_path / "run"),   # completion cache
    })
    (tmp_path / "run").mkdir(mode=0o700, exist_ok=True)
    return e


@pytest.fixture
def run(bindir, env, tmp_path):
    def _run(tool, *args, token=True, input=None, extra_env=None):
        e = dict(env)
        if token:
            e["BEARER_TOKEN"] = make_jwt()
        if extra_env:
            e.update(extra_env)
        return subprocess.run([os.path.join(bindir, tool), *map(str, args)], env=e, cwd=str(tmp_path),
                              capture_output=True, text=True, input=input, timeout=120)
    return _run
