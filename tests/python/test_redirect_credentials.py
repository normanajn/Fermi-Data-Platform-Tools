"""Issue #3: origin-bound credential headers (MetaCat X-Authentication-Token)
must not follow a redirect to another origin."""

import http.server
import os
import subprocess
import threading

import pytest


class Recorder(http.server.ThreadingHTTPServer):
    """Records X-Authentication-Token per path; /go/<url> redirects to <url>."""

    def __init__(self):
        self.seen = []
        server = self

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                server.seen.append((self.path, self.headers.get("X-Authentication-Token")))
                if self.path.startswith("/go/"):
                    self.send_response(302)
                    self.send_header("Location", self.path[len("/go/"):])
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                body = b"[]"
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *a):
                pass

        super().__init__(("127.0.0.1", 0), H)
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def url(self, host="127.0.0.1"):
        return "http://%s:%d" % (host, self.server_port)


@pytest.fixture
def servers():
    a, b = Recorder(), Recorder()
    yield a, b
    for s in (a, b):
        s.shutdown()
        s.server_close()


def namespaces(bindir, env, tmp_path, metacat_url):
    session = tmp_path / "session"
    session.write_text("synthetic-secret")
    return subprocess.run([os.path.join(bindir, "fdp-meta"), "namespaces", "--set", "endpoints.metacat=" + metacat_url,
                           "--set", "metacat.token_file=" + str(session)],
                          env=env, cwd=str(tmp_path), capture_output=True, text=True, timeout=60)


def test_cross_origin_redirect_drops_metacat_token(bindir, env, tmp_path, servers):
    a, b = servers
    # 127.0.0.1:A -> localhost:B (other host and port)
    r = namespaces(bindir, env, tmp_path, a.url() + "/go/" + b.url("localhost") + "/app")
    assert r.returncode == 0, r.stderr
    assert a.seen and a.seen[0][1] == "synthetic-secret"
    assert b.seen and all(tok is None for _, tok in b.seen), b.seen


def test_same_origin_redirect_keeps_token_and_return_does_not_restore(bindir, env, tmp_path, servers):
    a, b = servers
    # same origin: kept
    r = namespaces(bindir, env, tmp_path, a.url() + "/go/" + a.url() + "/app")
    assert r.returncode == 0, r.stderr
    assert [tok for _, tok in a.seen] == ["synthetic-secret", "synthetic-secret"]
    # A -> B -> back to A: dropped at B and not restored at A
    a.seen.clear()
    r = namespaces(bindir, env, tmp_path, a.url() + "/go/" + b.url() + "/go/" + a.url() + "/app")
    assert r.returncode == 0, r.stderr
    assert [tok for _, tok in a.seen] == ["synthetic-secret", None]
    assert [tok for _, tok in b.seen] == [None]
