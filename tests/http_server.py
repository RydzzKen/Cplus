# Server kecil untuk tes modul http (hanya dipakai tests/run.sh)
#   GET  /api   -> 200 "halo dari server"
#   POST /api   -> 200 "terima: <body>"
#   GET  /pindah-> 302 ke /api
#   GET  /404   -> 404 "tidak ada"
#   GET  /json  -> 200 JSON (untuk tes modul json)
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer

class H(BaseHTTPRequestHandler):
    def _send(self, code, body, extra=None):
        data = body.encode()
        self.send_response(code)
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path == "/api":
            self._send(200, "halo dari server", {
                "X-Test": "cplus-test",
                "Content-Type": "text/plain",
            })
        elif self.path == "/pindah":
            self._send(302, "", {
                "Location": "/api",
                "X-Redirect": "redirect-only",
            })
        elif self.path == "/json":   self._send(200, '{"message": "Hello, World!", "status": 200, "user": {"name": "Budi"}, "items": [{"title": "satu"}, {"title": "dua"}]}')
        else:                        self._send(404, "tidak ada")

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        body = self.rfile.read(n).decode()
        ctype = self.headers.get("Content-Type", "")
        self._send(200, "terima: %s (%s)" % (body, ctype))

    def log_message(self, *a): pass

srv = HTTPServer(("127.0.0.1", 0), H)
print(srv.server_address[1], flush=True)   # beri tahu port ke pemanggil
srv.serve_forever()
