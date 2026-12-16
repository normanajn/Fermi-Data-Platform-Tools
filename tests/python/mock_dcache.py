"""Minimal dCache-like WebDAV server for offline tests.

Implements the subset of dCache behaviour libfdp relies on:

* PROPFIND (Depth 0/1) returning d:multistatus with the dCache
  ``Checksums`` property (adler32),
* GET with Range and an RFC 3230 ``Digest`` header when ``Want-Digest`` is sent,
* GET/PUT redirected (302/307) from the door to a "pool" URL carrying a
  dcache-http-uuid, like the real door does,
* PUT that refuses to overwrite (403, "Operation not permitted"),
  verifies a ``Digest: adler32=`` request header (409 on mismatch),
* DELETE, MKCOL (405 if it exists, 409 if the parent is missing),
* WebDAV third-party COPY (pull mode) with a perf-marker stream,
* bearer-token auth: everything outside /amsc/public needs an
  ``Authorization: Bearer`` header; writes always need one.

Run standalone:  python mock_dcache.py --port 8080 --root /tmp/mockroot
"""

import argparse
import base64
import email.utils
import json
import os
import re
import shutil
import threading
import time
import urllib.parse
import uuid
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from xml.sax.saxutils import escape

PUBLIC = "/amsc/public"


def adler32_file(path):
    value = 1
    with open(path, "rb") as f:
        while True:
            chunk = f.read(1 << 20)
            if not chunk:
                break
            value = zlib.adler32(chunk, value)
    return "%08x" % (value & 0xFFFFFFFF)


def make_session_token(user, lifetime=3600):
    def b64(d):
        return base64.urlsafe_b64encode(json.dumps(d).encode()).rstrip(b"=").decode()
    return b64({"alg": "HS256"}) + "." + b64({"sub": user, "exp": int(time.time()) + lifetime,
                                               "iat": int(time.time()), "n": uuid.uuid4().hex}) + ".sig"


class MetaCatState:
    """In-memory MetaCat: namespaces, datasets and files."""

    def __init__(self):
        self.namespaces = {}     # name -> dict
        self.datasets = {}       # "ns:name" -> dict
        self.files = {}          # "ns:name" -> dict
        self.members = {}        # "ns:ds" -> [file did]
        self.sessions = set()


class State:
    def __init__(self, root):
        self.root = root
        self.metacat = MetaCatState()
        self.requests = []          # (method, path, has_auth)
        self.lock = threading.Lock()
        self.fail_next_put = 0      # inject transient 503s
        self.corrupt_next_put = 0   # store damaged data (bypasses the Digest check)
        self.slow_get = 0.0         # seconds spread over each GET body (stall-free slow transfer)
        self.deny_propfind = set()  # namespace paths whose PROPFIND answers 403
        self.extra_hrefs = {}       # path -> [(href, is_dir)] added to its listing (hostile server)
        self.copy_delay = 0.0       # seconds of silence between COPY response headers and body


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "mock-dcache/1.0"

    # ------------------------------------------------------------ helpers
    @property
    def state(self):
        return self.server.state

    def log_message(self, fmt, *args):  # quiet
        pass

    def _path(self):
        parsed = urllib.parse.urlsplit(self.path)
        return urllib.parse.unquote(parsed.path), urllib.parse.parse_qs(parsed.query)

    def _fs(self, path):
        return os.path.join(self.state.root, path.lstrip("/"))

    def _send(self, code, body=b"", headers=None, ctype="text/plain"):
        if isinstance(body, str):
            body = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Date", email.utils.formatdate(usegmt=True))
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def _drain(self):
        # Once per request: do_PROPFIND drains before _deny() drains again,
        # and a second read of Content-Length bytes would block forever.
        if getattr(self, "_drained", None) is self.headers:
            return
        self._drained = self.headers
        n = int(self.headers.get("Content-Length") or 0)
        if n:
            self.rfile.read(n)
        elif self.headers.get("Transfer-Encoding", "").lower() == "chunked":
            self._read_chunked()

    def _read_chunked(self):
        data = bytearray()
        while True:
            line = self.rfile.readline().strip()
            size = int(line.split(b";")[0], 16)
            if size == 0:
                self.rfile.readline()
                return bytes(data)
            data += self.rfile.read(size)
            self.rfile.readline()

    def _authorized(self, path, write):
        auth = self.headers.get("Authorization", "")
        has = auth.startswith("Bearer ") and len(auth) > 10
        with self.state.lock:
            self.state.requests.append((self.command, path, has))
        if write:
            return has
        return has or path == PUBLIC or path.startswith(PUBLIC + "/") or path in ("/amsc", "/amsc/")

    def _deny(self):
        self._drain()
        self._send(401, "<html><title>401 Unauthorized</title></html>", {"WWW-Authenticate": "Bearer"},
                   "text/html")

    def _on_pool(self, query):
        return "dcache-http-uuid" in query

    def _redirect(self, code):
        self._drain_if_not_expect()
        sep = "&" if "?" in self.path else "?"
        loc = "http://%s:%d%s%sdcache-http-uuid=%s" % (self.server.server_address[0], self.server.server_address[1],
                                                     self.path, sep, uuid.uuid4())
        # Like a door redirecting to a pool on another host: the client opens a
        # new connection, so close this one (an unread Expect: 100-continue
        # body must not be parsed as the next request).
        self._send(code, "", {"Location": loc, "Connection": "close"})
        self.close_connection = True

    def _drain_if_not_expect(self):
        # With Expect: 100-continue the client has not sent the body yet.
        if self.headers.get("Expect", "").lower() != "100-continue":
            self._drain()

    def _entry_xml(self, href, fs_path):
        st = os.stat(fs_path)
        is_dir = os.path.isdir(fs_path)
        mtime = email.utils.formatdate(st.st_mtime, usegmt=True)
        props = ["<d:displayname>%s</d:displayname>" % escape(os.path.basename(href.rstrip("/")) or "/"),
                 "<d:getlastmodified>%s</d:getlastmodified>" % mtime]
        missing = []
        if is_dir:
            props.append("<d:resourcetype><d:collection/></d:resourcetype>")
            missing.append("<d:getcontentlength/>")
            href = href.rstrip("/") + "/"
        else:
            props.append("<d:getcontentlength>%d</d:getcontentlength>" % st.st_size)
            props.append("<ns1:Checksums>adler32=%s</ns1:Checksums>" % adler32_file(fs_path))
            missing.append("<d:resourcetype/>")
        xml = "<d:response><d:href>%s</d:href>" % escape(urllib.parse.quote(href))
        xml += "<d:propstat><d:prop>%s</d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat>" % "".join(props)
        xml += "<d:propstat><d:prop>%s</d:prop><d:status>HTTP/1.1 404 Not Found</d:status></d:propstat>" % "".join(missing)
        return xml + "</d:response>"

    # ------------------------------------------------------------ methods
    def do_PROPFIND(self):
        path, _ = self._path()
        self._drain()
        if not self._authorized(path, False):
            return self._deny()
        if path.rstrip("/") in self.state.deny_propfind:
            return self._send(403, "Forbidden")
        fs_path = self._fs(path)
        if not os.path.exists(fs_path):
            return self._send(404, "Not Found")
        depth = self.headers.get("Depth", "1")
        parts = [self._entry_xml(path, fs_path)]
        if depth != "0" and os.path.isdir(fs_path):
            for name in sorted(os.listdir(fs_path)):
                parts.append(self._entry_xml(path.rstrip("/") + "/" + name, os.path.join(fs_path, name)))
            for href, is_dir in self.state.extra_hrefs.get(path.rstrip("/"), []):
                kind = "<d:resourcetype><d:collection/></d:resourcetype>" if is_dir else \
                       "<d:getcontentlength>1</d:getcontentlength>"
                parts.append("<d:response><d:href>%s</d:href><d:propstat><d:prop>%s</d:prop>"
                             "<d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>" % (escape(href), kind))
        body = ('<?xml version="1.0" encoding="utf-8" ?><d:multistatus xmlns:d="DAV:" '
                'xmlns:ns1="http://www.dcache.org/2013/webdav">' + "".join(parts) + "</d:multistatus>")
        self._send(207, body, ctype="application/xml; charset=utf-8")

    def do_HEAD(self):
        self.do_GET()

    def do_GET(self):
        path, query = self._path()
        if path.startswith("/mc/") or path.startswith("/mcauth/"):
            return self._metacat("GET", path, query, b"")
        if not self._authorized(path, False):
            return self._deny()
        fs_path = self._fs(path)
        if not os.path.isfile(fs_path):
            return self._send(404, "Not Found")
        if not self._on_pool(query) and self.command == "GET":
            return self._redirect(302)
        with open(fs_path, "rb") as f:
            data = f.read()
        headers = {"Accept-Ranges": "bytes"}
        if "adler32" in self.headers.get("Want-Digest", "").lower():
            headers["Digest"] = "adler32=" + adler32_file(fs_path)
        rng = self.headers.get("Range")
        if rng and rng.startswith("bytes="):
            start = int(rng[6:].split("-")[0])
            if start >= len(data):
                return self._send(416, "")
            headers["Content-Range"] = "bytes %d-%d/%d" % (start, len(data) - 1, len(data))
            return self._send(206, data[start:], headers, "application/octet-stream")
        if self.state.slow_get and self.command == "GET":
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(data)))
            for k, v in headers.items():
                self.send_header(k, v)
            self.end_headers()
            chunks = 10
            step = max(1, len(data) // chunks)
            for i in range(0, len(data), step):
                self.wfile.write(data[i:i + step])
                self.wfile.flush()
                time.sleep(self.state.slow_get / chunks)
            return
        self._send(200, data, headers, "application/octet-stream")

    def do_PUT(self):
        path, query = self._path()
        if not self._authorized(path, True):
            return self._deny()
        fs_path = self._fs(path)
        if os.path.exists(fs_path):
            self._drain_if_not_expect()
            return self._send(403, "<html><title>Operation not permitted</title></html>", ctype="text/html")
        if not os.path.isdir(os.path.dirname(fs_path)):
            self._drain_if_not_expect()
            return self._send(409, "Conflict")
        if not self._on_pool(query):
            return self._redirect(307)
        with self.state.lock:
            if self.state.fail_next_put > 0:
                self.state.fail_next_put -= 1
                self._drain_if_not_expect()
                return self._send(503, "Service Unavailable")
        if self.headers.get("Expect", "").lower() == "100-continue":
            self.send_response_only(100)
            self.end_headers()
        if self.headers.get("Transfer-Encoding", "").lower() == "chunked":
            data = self._read_chunked()
        else:
            data = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        corrupt = False
        with self.state.lock:
            if self.state.corrupt_next_put > 0:
                self.state.corrupt_next_put -= 1
                corrupt = True
        if corrupt:
            data = bytes([data[0] ^ 0xFF]) + data[1:] if data else b"x"
        digest = self.headers.get("Digest", "")
        if digest.lower().startswith("adler32=") and not corrupt:
            want = digest.split("=", 1)[1].strip().lower()
            got = "%08x" % (zlib.adler32(data) & 0xFFFFFFFF)
            if want != got:
                return self._send(409, "Checksum mismatch")
        with open(fs_path, "wb") as f:
            f.write(data)
        self._send(201, "")

    def do_POST(self):
        path, query = self._path()
        n = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(n) if n else b""
        if path.startswith("/mc/"):
            return self._metacat("POST", path, query, body)
        self._send(404, "Not Found")

    # ------------------------------------------------------------ MetaCat
    def _json(self, code, obj, seq=False):
        if seq:
            body = "".join("\x1e" + json.dumps(o) + "\n" for o in obj)
            return self._send(code, body, ctype="application/json-seq")
        return self._send(code, json.dumps(obj), ctype="application/json")

    def _metacat(self, method, path, query, body):
        mc = self.state.metacat
        q = {k: v[0] for k, v in query.items()}
        if path == "/mcauth/auth":
            auth = self.headers.get("Authorization", "")
            if not auth.lower().startswith("bearer ") or q.get("method") != "token":
                return self._send(401, "no token")
            tok = make_session_token(q.get("username", "nobody"))
            mc.sessions.add(tok)
            return self._send(200, "", {"X-Authentication-Token": tok})
        op = path[len("/mc/"):]
        authed = self.headers.get("X-Authentication-Token") in mc.sessions
        if op == "data/version":
            return self._send(200, "4.1.4")
        if op == "data/namespaces":
            return self._json(200, list(mc.namespaces.values()))
        if op == "data/namespace":
            ns = mc.namespaces.get(q.get("name"))
            return self._json(200, ns) if ns else self._send(404, "Namespace not found")
        if op == "data/datasets":
            return self._json(200, list(mc.datasets.values()))
        if op == "data/dataset":
            ds = mc.datasets.get(q.get("dataset"))
            return self._json(200, ds) if ds else self._send(404, "Dataset not found")
        if op == "data/dataset_files":
            dids = mc.members.get(q.get("dataset"))
            if dids is None:
                return self._send(404, "Dataset not found")
            return self._json(200, [mc.files[d] for d in dids], seq=True)
        if op == "data/file":
            did = "%s:%s" % (q.get("namespace"), q.get("name"))
            f = mc.files.get(did)
            return self._json(200, f) if f else self._send(404, "File not found")
        if op == "data/query":
            mql = body.decode()
            out = list(mc.files.values())
            m = re.match(r"files from (\S+)", mql)
            if m:
                out = [mc.files[d] for d in mc.members.get(m.group(1), [])]
            m = re.match(r"files where (name|fn\.path) = '(.*)'", mql)
            if m:
                key, val = m.groups()
                out = [f for f in out if (f["name"] if key == "name" else f["metadata"].get("fn.path")) == val]
            if q.get("with_meta") != "yes":
                out = [{k: v for k, v in f.items() if k != "metadata"} for f in out]
            return self._json(200, out, seq=True)
        # ---- writes
        if not authed:
            return self._send(401, "Authentication required")
        if op == "data/create_namespace":
            name = q["name"]
            if name in mc.namespaces:
                return self._send(409, "Namespace already exists")
            mc.namespaces[name] = {"name": name, "owner_role": q.get("owner_role"), "owner_user": "tester",
                                   "description": q.get("description")}
            return self._json(200, mc.namespaces[name])
        if op == "data/create_dataset":
            p = json.loads(body)
            did = "%s:%s" % (p["namespace"], p["name"])
            if p["namespace"] not in mc.namespaces:
                return self._send(404, "Namespace not found")
            if did in mc.datasets:
                return self._send(409, "Dataset already exists")
            mc.datasets[did] = dict(p, file_count=0)
            mc.members[did] = []
            return self._json(200, mc.datasets[did])
        if op == "data/update_dataset":
            ds = mc.datasets.get(q.get("dataset"))
            if not ds:
                return self._send(404, "Dataset not found")
            p = json.loads(body)
            ds["metadata"].update(p.get("metadata", {}))
            return self._json(200, ds)
        if op == "data/declare_files":
            did = q.get("dataset")
            if did not in mc.datasets:
                return self._send(404, "Dataset not found")
            files = json.loads(body)
            for f in files:
                for k in f.get("metadata", {}):
                    if "." not in k:
                        return self._send(488, "Invalid metadata key " + k)
                fd = "%s:%s" % (f["namespace"], f["name"])
                if fd in mc.files:
                    return self._send(409, "Files already exist\n" + fd)
            out = []
            if q.get("dry_run") != "yes":
                for f in files:
                    fd = "%s:%s" % (f["namespace"], f["name"])
                    rec = dict(f, fid=uuid.uuid4().hex[:16])
                    mc.files[fd] = rec
                    mc.members[did].append(fd)
                    out.append({"namespace": f["namespace"], "name": f["name"], "fid": rec["fid"]})
                mc.datasets[did]["file_count"] = len(mc.members[did])
            return self._json(200, out)
        if op == "data/update_file_meta":
            p = json.loads(body)
            out = []
            for spec in p["files"]:
                fd = "%s:%s" % (spec.get("namespace"), spec.get("name"))
                f = mc.files.get(fd)
                if not f:
                    return self._send(404, "File not found " + fd)
                if p.get("mode") == "replace":
                    f["metadata"] = dict(p["metadata"])
                else:
                    f["metadata"].update(p["metadata"])
                out.append({"namespace": f["namespace"], "name": f["name"], "fid": f["fid"]})
            return self._json(200, out)
        return self._send(404, "unknown MetaCat call " + op)

    def do_DELETE(self):
        path, _ = self._path()
        self._drain()
        if not self._authorized(path, True):
            return self._deny()
        fs_path = self._fs(path)
        if not os.path.exists(fs_path):
            return self._send(404, "Not Found")
        if os.path.isdir(fs_path):
            if os.listdir(fs_path):
                return self._send(403, "Directory not empty")
            os.rmdir(fs_path)
        else:
            os.remove(fs_path)
        self._send(204, "")

    def do_MKCOL(self):
        path, _ = self._path()
        self._drain()
        if not self._authorized(path, True):
            return self._deny()
        fs_path = self._fs(path)
        if os.path.exists(fs_path):
            return self._send(405, "Method Not Allowed")
        if not os.path.isdir(os.path.dirname(fs_path.rstrip("/"))):
            return self._send(409, "Conflict")
        os.mkdir(fs_path)
        self._send(201, "")

    def do_COPY(self):
        # Pull-mode third-party copy: Source header names a URL on this server.
        path, _ = self._path()
        self._drain()
        if not self._authorized(path, True):
            return self._deny()
        source = self.headers.get("Source")
        if not source or not self.headers.get("TransferHeaderAuthorization"):
            return self._send(400, "Source and TransferHeaderAuthorization required")
        src_path = urllib.parse.unquote(urllib.parse.urlsplit(source).path)
        src_fs = self._fs(src_path)
        dst_fs = self._fs(path)
        if not os.path.isfile(src_fs):
            body = "failure: source not found\n"
        elif os.path.exists(dst_fs):
            body = "failure: destination exists\n"
        else:
            shutil.copyfile(src_fs, dst_fs)
            size = os.path.getsize(dst_fs)
            body = ("Perf Marker\n    Timestamp: %d\n    Stripe Index: 0\n    Stripe Bytes Transferred: %d\n"
                    "    Total Stripe Count: 1\nEnd\nsuccess: Created\n" % (int(time.time()), size))
        if self.state.copy_delay:
            self.send_response(202)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.flush()
            time.sleep(self.state.copy_delay)
            try:
                self.wfile.write(body.encode())
            except OSError:     # the client cancelled
                self.close_connection = True
            return
        self._send(202, body, ctype="text/perf-marker-stream")


class MockDCache:
    """Context manager running the server on a free port in a thread."""

    def __init__(self, root):
        self.state = State(root)
        self.httpd = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.httpd.daemon_threads = True
        self.httpd.state = self.state
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)

    @property
    def url(self):
        host, port = self.httpd.server_address
        return "http://%s:%d" % (host, port)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, *exc):
        self.httpd.shutdown()
        self.httpd.server_close()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--root", required=True, help="directory holding the fake namespace")
    args = ap.parse_args()
    os.makedirs(os.path.join(args.root, "amsc/public"), exist_ok=True)
    httpd = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    httpd.state = State(args.root)
    print("mock dCache on http://127.0.0.1:%d serving %s" % (args.port, args.root))
    httpd.serve_forever()


if __name__ == "__main__":
    main()
