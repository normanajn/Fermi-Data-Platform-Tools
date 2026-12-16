"""Regression tests for the second security review (issues #10-#24)."""

import json
import os
import re
import shutil
import socket
import ssl
import subprocess
import sys
import threading
import time

import pytest

from conftest import make_jwt

posix = pytest.mark.skipif(os.name == "nt", reason="POSIX symlinks and permissions")


def helper(bindir, env, tmp_path, *args):
    exe = os.path.join(bindir, "fdp-test-helper" + (".exe" if os.name == "nt" else ""))
    if not os.path.exists(exe):
        pytest.skip("fdp-test-helper not built (FDP_BUILD_TESTS=OFF)")
    r = subprocess.run([exe, *map(str, args)], env=dict(env, BEARER_TOKEN=make_jwt()), cwd=str(tmp_path),
                       capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


def methods(mock, *names):
    return [(m, p) for m, p, _ in mock.state.requests if m in names]


# ------------------------------------------------------------------ #10
def test_helper_arguments_reach_the_child_unchanged(bindir, env, tmp_path):
    # Windows: no cmd.exe between libfdp and htgettoken.
    exe = os.path.join(bindir, "fdp-test-helper" + (".exe" if os.name == "nt" else ""))
    if not os.path.exists(exe):
        pytest.skip("fdp-test-helper not built")
    nasty = 'x&echo INJECTED&%PATH%^|<>" \\"end\\'
    if os.name == "nt":
        nasty = nasty.replace("|", "").replace("<", "").replace(">", "")
    log = tmp_path / "argv.log"
    e = dict(env, FDP_TOKEN_HTGETTOKEN=exe, FDP_HELPER_ARGV_LOG=str(log), FDP_TRANSFER_CA_FILE=nasty)
    r = subprocess.run([os.path.join(bindir, "fdp-token"), "get", "--no-browser", "--role", "duneread"], env=e,
                       cwd=str(tmp_path), capture_output=True, text=True, timeout=60)
    assert r.returncode == 4
    assert "--cafile=" + nasty in log.read_text().split("\n")
    assert "INJECTED" not in r.stdout


@pytest.mark.parametrize("role", ["probe&ver&probe", "a b", "$(id)", "../x", "-x", "a%PATH%", 'q"'])
def test_unsafe_role_names_are_refused(run, role):
    r = run("fdp-token", "get", "--no-browser", "--role", role, token=False,
            extra_env={"FDP_TOKEN_HTGETTOKEN": sys.executable})
    assert r.returncode == 2 and "role" in r.stderr, (r.returncode, r.stderr)


# ------------------------------------------------------------------ #11
def test_foreign_xrootd_server_is_refused(run):
    r = run("fdp-ls", "root://foreign.invalid//amsc/dune")
    if "no XRootD support" in r.stderr:
        pytest.skip("built without XRootD")
    assert r.returncode == 11, (r.returncode, r.stderr)
    assert "bearer token" in r.stderr and "endpoints.xrootd" in r.stderr


# ------------------------------------------------------------------ #12
def test_http2_trace_does_not_leak_session_token(bindir, env, tmp_path):
    pytest.importorskip("h2")
    if not shutil.which("openssl"):
        pytest.skip("needs the openssl command")
    import h2.config
    import h2.connection
    import h2.events
    key, cert = tmp_path / "key.pem", tmp_path / "cert.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", str(key), "-out", str(cert),
                    "-days", "2", "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost"],
                   check=True, capture_output=True)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert, key)
    ctx.set_alpn_protocols(["h2", "http/1.1"])   # vcpkg's libcurl has no HTTP/2
    seen = []
    lst = socket.socket()
    lst.bind(("127.0.0.1", 0))
    lst.listen()

    def serve():
        sock, _ = lst.accept()
        with ctx.wrap_socket(sock, server_side=True) as s:
            if s.selected_alpn_protocol() != "h2":
                req = b""
                while b"\r\n\r\n" not in req:
                    req += s.recv(65536)
                seen.extend(line.partition(b": ")[::2] for line in req.split(b"\r\n"))
                s.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 2\r\n"
                          b"Connection: close\r\n\r\n[]")
                return
            c = h2.connection.H2Connection(config=h2.config.H2Configuration(client_side=False))
            c.initiate_connection()
            s.sendall(c.data_to_send())
            while True:
                data = s.recv(65536)
                if not data:
                    return
                for e in c.receive_data(data):
                    if isinstance(e, h2.events.RequestReceived):
                        seen.extend(e.headers)
                    if isinstance(e, h2.events.StreamEnded):
                        c.send_headers(e.stream_id, [(":status", "200"), ("content-type", "application/json")])
                        c.send_data(e.stream_id, b"[]", end_stream=True)
                s.sendall(c.data_to_send())

    threading.Thread(target=serve, daemon=True).start()
    session = tmp_path / "session"
    session.write_text("synthetic-h2-secret")
    r = subprocess.run([os.path.join(bindir, "fdp-meta"), "namespaces",
                        "--set", "endpoints.metacat=https://localhost:%d" % lst.getsockname()[1],
                        "--set", "metacat.token_file=%s" % session, "--set", "transfer.verbose=true",
                        "--set", "transfer.ca_file=%s" % cert], env=env, capture_output=True, text=True, timeout=60)
    lst.close()
    assert r.returncode == 0, r.stderr
    assert b"synthetic-h2-secret" in b" ".join(v if isinstance(v, bytes) else v.encode() for _, v in seen)
    assert "* " in r.stderr                      # the trace itself is still there
    assert "synthetic-h2-secret" not in r.stderr


# ------------------------------------------------------------------ #14
@posix
def test_session_writer_does_not_follow_planted_links(run, tmp_path):
    shared = tmp_path / "shared"
    shared.mkdir()
    victim = tmp_path / "victim"
    victim.write_text("ORIGINAL")
    session = shared / "session"
    now = int(time.time())
    for epoch in range(now - 2, now + 90):
        os.symlink(victim, "%s.tmp%d" % (session, epoch))
    r = run("fdp-meta", "login", extra_env={"FDP_METACAT_TOKEN_FILE": str(session)})
    assert r.returncode == 0, r.stderr
    assert victim.read_text() == "ORIGINAL"
    assert session.is_file() and not session.is_symlink()
    assert (session.stat().st_mode & 0o777) == 0o600


# ------------------------------------------------------------------ #15
@posix
def test_resume_does_not_write_through_a_link(run, tmp_path, mock):
    (mock.root / "amsc/public/dune/file").write_bytes(b"ORIGINALINJECTED")
    for make in (os.symlink, os.link):           # a symlink and a hard link
        victim = tmp_path / ("victim-" + make.__name__)
        victim.write_bytes(b"ORIGINAL")
        out = tmp_path / ("out-" + make.__name__)
        make(victim, str(out) + ".fdp-part")
        r = run("fdp-get", "--resume", "/amsc/public/dune/file", out, token=False)
        assert r.returncode != 0
        assert victim.read_bytes() == b"ORIGINAL"
        assert not out.exists()


@posix
def test_fresh_download_replaces_a_planted_part_link(run, tmp_path):
    victim = tmp_path / "victim"
    victim.write_bytes(b"ORIGINAL")
    os.symlink(victim, tmp_path / "out.fdp-part")
    r = run("fdp-get", "/amsc/public/dune/hello.txt", tmp_path / "out", token=False)
    assert r.returncode == 0, r.stderr
    assert victim.read_bytes() == b"ORIGINAL"
    assert (tmp_path / "out").read_bytes() == b"hello world\n" and not (tmp_path / "out").is_symlink()


@posix
def test_recursive_get_stays_below_the_destination(run, tmp_path, mock):
    tree = mock.root / "amsc/public/tree"
    (tree / "sub" / "deep").mkdir(parents=True)
    (tree / "ok").write_text("ok")
    (tree / "sub" / "new").write_text("INJECTED")
    (tree / "sub" / "deep" / "new").write_text("INJECTED")
    outside = tmp_path / "outside"
    outside.mkdir()
    (tmp_path / "out" / "tree").mkdir(parents=True)
    os.symlink(outside, tmp_path / "out" / "tree" / "sub")
    r = run("fdp-get", "-R", "/amsc/public/tree", tmp_path / "out", token=False)
    assert r.returncode != 0 and "symbolic link" in r.stderr
    assert list(outside.iterdir()) == []
    assert (tmp_path / "out/tree/ok").read_text() == "ok"     # the rest is still transferred


@posix
def test_destination_named_by_the_user_may_be_a_link(run, tmp_path, mock):
    real = tmp_path / "bigdisk"
    real.mkdir()
    os.symlink(real, tmp_path / "data")
    r = run("fdp-get", "-R", "/amsc/public/dune", tmp_path / "data", token=False)
    assert r.returncode == 0, r.stderr
    assert (real / "dune" / "hello.txt").read_bytes() == b"hello world\n"


# ------------------------------------------------------------------ #16
@pytest.mark.parametrize("href,is_dir", [("/amsc/dune/private.dat", False), ("/amsc/public/tree/../dune/hello.txt", False),
                                         ("/amsc/public/treeish", False), ("/amsc/public", True),
                                         ("/amsc/public/tree/a/b", False)])
def test_listing_outside_the_directory_is_refused(run, mock, tmp_path, href, is_dir):
    (mock.root / "amsc/public/tree").mkdir()
    mock.state.extra_hrefs["/amsc/public/tree"] = [(href, is_dir)]
    r = run("fdp-rm", "-Rf", "/amsc/public/tree")
    assert r.returncode == 8, (r.returncode, r.stderr)
    assert methods(mock, "DELETE") == []
    assert (mock.root / "amsc/dune/private.dat").exists()
    assert run("fdp-get", "-R", "/amsc/public/tree", tmp_path / "o", token=False).returncode == 8
    assert run("fdp-ls", "-R", "/amsc/public/tree", token=False).returncode == 8


def test_listing_accepts_special_names_and_absolute_hrefs(run, mock):
    d = mock.root / "amsc/public/odd"
    d.mkdir()
    for n in ("a b", "per%cent", "plus+x", "üml"):
        (d / n).write_text("x")
    mock.state.extra_hrefs["/amsc/public/odd"] = [("https://door.example:2880/amsc/public/odd/zz", False)]
    r = run("fdp-ls", "--json", "/amsc/public/odd", token=False)
    assert r.returncode == 0, r.stderr
    import unicodedata
    names = {unicodedata.normalize("NFC", e["name"]) for e in json.loads(r.stdout)}
    assert names == {"a b", "per%cent", "plus+x", "üml", "zz"}


# ------------------------------------------------------------------ #18
def test_cancelled_put_changes_nothing(bindir, env, tmp_path, mock):
    (mock.root / "amsc/dune/existing").write_text("ORIGINAL")
    (tmp_path / "src").write_text("NEW")
    r = helper(bindir, env, tmp_path, "cancel_put", tmp_path / "src", "/amsc/dune/existing")
    assert [i["code"] for i in r["items"]] == [10]
    assert (mock.root / "amsc/dune/existing").read_text() == "ORIGINAL"
    r = helper(bindir, env, tmp_path, "cancel_put", tmp_path / "src", "/amsc/dune/newdir/x")
    assert methods(mock, "DELETE", "PUT", "MKCOL") == []


def test_cancelled_get_changes_nothing(bindir, env, tmp_path):
    (tmp_path / "out").write_text("ORIGINAL")
    r = helper(bindir, env, tmp_path, "cancel_get", "/amsc/public/dune/hello.txt", tmp_path / "out")
    assert [i["code"] for i in r["items"]] == [10]
    assert (tmp_path / "out").read_text() == "ORIGINAL"


# ------------------------------------------------------------------ #19
@pytest.mark.parametrize("jobs", ["1", "4"])
@pytest.mark.parametrize("order", [("a.fdp-part", "a"), ("a", "a.fdp-part", "a.fdp-part2")])
def test_part_files_do_not_collide_with_destinations(run, tmp_path, mock, jobs, order):
    for n in order:
        (mock.root / "amsc/public/dune" / n).write_text("content of " + n)
    out = tmp_path / "out"
    r = run("fdp-get", "-j", jobs, *["/amsc/public/dune/" + n for n in order], str(out) + "/", token=False)
    assert r.returncode == 0, r.stderr
    assert {p.name: p.read_text() for p in out.iterdir()} == {n: "content of " + n for n in order}


# ------------------------------------------------------------------ #20
def test_metacat_session_is_bound_to_its_service(run, mock, tmp_path):
    mc = mock.state.metacat
    seen = []
    cls = mock.httpd.RequestHandlerClass
    orig = cls._metacat

    def spy(self, method, path, query, body):
        seen.append((path, self.headers.get("X-Authentication-Token")))
        return orig(self, method, path, query, body)
    cls._metacat = spy
    try:
        assert run("fdp-meta", "login").returncode == 0
        assert run("fdp-meta", "namespaces", token=False).returncode == 0
        assert seen[-1][1] in mc.sessions                       # issuing service: sent
        other = mock.url.replace("127.0.0.1", "localhost") + "/mc"
        r = run("fdp-meta", "namespaces", "--set", "endpoints.metacat=" + other, token=False)
        assert r.returncode == 0, r.stderr
        assert seen[-1][1] is None                              # another service: anonymous
        r = run("fdp-meta", "whoami", "--set", "endpoints.metacat=" + other, token=False)
        assert r.returncode != 0
    finally:
        cls._metacat = orig


# ------------------------------------------------------------------ #21
@posix
@pytest.mark.parametrize("how", ["self", "thread"])
def test_clearing_output_callback_during_get(bindir, env, tmp_path, how):
    pydir = os.environ.get("FDP_PYTHONPATH")
    if not pydir:
        pytest.skip("fdptools not built")
    fake = tmp_path / "helper"
    fake.write_text("#!/bin/sh\necho one\nsleep 1\necho two\nexit 1\n")
    fake.chmod(0o700)
    code = """
import sys, threading
from fdptools import Config, Client
cfg = Config(); cfg.set("token.dir", sys.argv[1]); cfg.set("token.htgettoken", sys.argv[2])
client = Client(cfg); tm = client.tokens(); first = threading.Event()
class Callback:
    def __call__(self, line):
        first.set()
        if sys.argv[3] == "self": tm.set_output_callback(None)
def get():
    try: tm.get("synthetic", False, True, True)
    except Exception as e: print(type(e).__name__)
tm.set_output_callback(Callback())
t = threading.Thread(target=get); t.start(); first.wait(10)
if sys.argv[3] == "thread": tm.set_output_callback(None)
t.join()
"""
    r = subprocess.run([sys.executable, "-c", code, str(tmp_path), str(fake), how], env=dict(env, PYTHONPATH=pydir),
                       capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stderr
    assert r.stdout.strip() == "FDPError"


# ------------------------------------------------------------------ #22
def test_put_refuses_two_sources_for_one_destination(run, tmp_path, mock):
    for n in "ab":
        (tmp_path / n).mkdir()
        (tmp_path / n / "same").write_text(n)
    r = run("fdp-put", "--replace", tmp_path / "a/same", tmp_path / "b/same", "/amsc/dune/")
    assert r.returncode != 0 and "same destination" in r.stderr
    assert (mock.root / "amsc/dune/same").read_text() == "a"
    assert len(methods(mock, "DELETE")) == 0


# ------------------------------------------------------------------ #23
def test_stalled_tpc_can_be_cancelled(bindir, env, tmp_path, mock):
    mock.state.copy_delay = 8
    (tmp_path / "tok").write_text(make_jwt())
    r = helper(bindir, env, tmp_path, "tpc_cancel", "/amsc/dune/private.dat", "/amsc/dune/copy.dat")
    assert r["code"] == 10
    assert r["ms"] < 4000
