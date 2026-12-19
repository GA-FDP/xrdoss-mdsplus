"""A stand-in Pelican federation on 127.0.0.1, plain HTTP.

One server answers the well-known document and acts as the director (a 307 to
the cache, with an authz query the plugin must not keep). The other is the
cache: Range requests, 206 with Content-Range, 404 for missing objects, and 401
unless the bearer token matches `token` (which a test may change mid-run).
A second cache serves only the /ns2 namespace, and the first one does not
serve it: the director sends /ns2 objects to the second.
"""
import http.server
import json
import os
import threading
import urllib.parse
from collections import Counter


def _serve(handler):
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


class Federation:
    def __init__(self, root, token):
        self.root = root
        self.token = token
        self.requests = Counter()       # cache GETs by object path
        self.ranges = Counter()         # cache GETs by (object path, Range header)
        self.peers = []                 # every cache GET, in order: (object path, client address)
        self.unauthorized = 0
        self.discovery = Counter()      # well-known and director GETs: "well-known" / "director"
        self._cache = _serve(self._cache_handler(lambda obj: not obj.startswith("/ns2/")))
        self.cache_origin = "http://127.0.0.1:%d" % self._cache.server_address[1]
        self._cache2 = _serve(self._cache_handler(lambda obj: obj.startswith("/ns2/")))
        self.cache2_origin = "http://127.0.0.1:%d" % self._cache2.server_address[1]
        self._fed = _serve(self._fed_handler())
        self.host = "127.0.0.1:%d" % self._fed.server_address[1]

    def close(self):
        for srv in (self._fed, self._cache, self._cache2):
            srv.shutdown()
            srv.server_close()

    def _fed_handler(fed):
        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                path = urllib.parse.urlsplit(self.path).path
                if path == "/.well-known/pelican-configuration":
                    fed.discovery["well-known"] += 1
                    body = json.dumps({"director_endpoint": "http://%s/director/" % fed.host}).encode()
                    self.send_response(200)
                    self.send_header("Content-Type", "application/json")
                    self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
                elif path.startswith("/director/"):
                    fed.discovery["director"] += 1
                    obj = path[len("/director"):]
                    self.send_response(307)
                    cache = fed.cache2_origin if obj.startswith("/ns2/") else fed.cache_origin
                    self.send_header("Location", cache + obj + "?authz=from-director")
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                else:
                    self.send_response(404)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
        return Handler

    def _cache_handler(fed, serves):
        class Handler(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"   # keep-alive, like a real cache

            def log_message(self, *args):
                pass

            def _send(self, code, body=b"", headers=None):
                self.send_response(code)
                for k, v in (headers or {}).items():
                    self.send_header(k, v)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                parts = urllib.parse.urlsplit(self.path)
                obj = parts.path
                fed.requests[obj] += 1
                fed.ranges[(obj, self.headers.get("Range"))] += 1
                fed.peers.append((obj, self.client_address))
                if parts.query:
                    return self._send(400)   # the plugin must drop the director's authz query
                if self.headers.get("Authorization") != "Bearer " + fed.token:
                    fed.unauthorized += 1
                    return self._send(401)
                fs = os.path.join(fed.root, obj.lstrip("/"))
                if not serves(obj) or not os.path.isfile(fs):
                    return self._send(404)
                with open(fs, "rb") as f:
                    data = f.read()
                rng = self.headers.get("Range")
                if not rng:
                    return self._send(200, data)
                lo, hi = rng.split("=", 1)[1].split("-")
                lo, hi = int(lo), min(int(hi), len(data) - 1)
                if lo >= len(data):
                    return self._send(416, headers={"Content-Range": "bytes */%d" % len(data)})
                self._send(206, data[lo:hi + 1],
                           {"Content-Range": "bytes %d-%d/%d" % (lo, hi, len(data))})
        return Handler
