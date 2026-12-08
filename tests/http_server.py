# Server kecil untuk tes modul http (hanya dipakai tests/run.sh)
#   GET  /api     -> 200 "halo dari server"
#   POST /api     -> 200 "terima: <body> (<content-type>)"
#   GET  /pindah  -> 302 ke /api
#   GET  /404     -> 404 "tidak ada"
#   GET  /json    -> 200 JSON (untuk tes modul json)
#   GET  /echo    -> 200 berisi nilai header request X-Custom ("none" kalau kosong)
#   GET  /cookies -> 200 dengan dua header Set-Cookie
#   *    /method  -> 200 berisi nama method yang diterima
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer

class H(BaseHTTPRequestHandler):
    def _send(self, code, body, extra=None):
        data = body.encode()
        self.send_response(code)
        for k, v in (extra or {}).items():
            if isinstance(v, list):
                for item in v:
                    self.send_header(k, item)
            else:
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
        elif self.path == "/echo":   self._send(200, self.headers.get("X-Custom", "none"))
        elif self.path == "/cookies": self._send(200, "ok", {
            "Set-Cookie": ["a=1; Path=/", "b=2; HttpOnly", "a=3; Secure"],
        })
        elif self.path == "/method": self._send(200, self.command)
        else:                        self._send(404, "tidak ada")

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        body_bytes = self.rfile.read(n)
        if self.path == "/binary":
            self._send(200, body_bytes.hex())
            return
        body = body_bytes.decode()
        ctype = self.headers.get("Content-Type", "")
        if self.path == "/echo":
            self._send(200, self.headers.get("X-Custom", "none"))
        elif self.path == "/method":
            self._send(200, self.command)
        else:
            self._send(200, "terima: %s (%s)" % (body, ctype))

    def do_PUT(self):
        self.do_POST()

    def do_DELETE(self):
        self.do_POST()

    def log_message(self, *a): pass

srv = HTTPServer(("127.0.0.1", 0), H)
print(srv.server_address[1], flush=True)   # beri tahu port ke pemanggil
srv.serve_forever()
