# SPDX-License-Identifier: MIT
"""Ephemeral loopback feed. Neither private key is served or embedded."""
import contextlib
import hashlib
import http.server
import json
import pathlib
import ssl
import subprocess
import sys
import threading

PORT = 18443


def generate(root):
    root.mkdir(exist_ok=True)
    def openssl(*args):
        subprocess.run(["openssl", *args], check=True, cwd=root)
    openssl("req", "-x509", "-nodes", "-newkey", "rsa:2048", "-days", "2",
            "-subj", "/CN=Test Root", "-addext", "basicConstraints=critical,CA:TRUE",
            "-keyout", "ca.key", "-out", "ca.pem")
    openssl("req", "-new", "-nodes", "-newkey", "rsa:2048", "-subj", "/CN=localhost",
            "-keyout", "server.key", "-out", "server.csr")
    (root / "extensions").write_text("subjectAltName=IP:127.0.0.1,DNS:localhost\n"
                                     "extendedKeyUsage=serverAuth\nbasicConstraints=CA:FALSE\n")
    openssl("x509", "-req", "-in", "server.csr", "-CA", "ca.pem", "-CAkey", "ca.key",
            "-CAcreateserial", "-days", "2", "-extfile", "extensions", "-out", "server.pem")
    openssl("genrsa", "-out", "signing.key", "2048")
    openssl("pkey", "-in", "signing.key", "-pubout", "-out", "signing.pub")


@contextlib.contextmanager
def serve(root, asset, platform, scenario):
    data = asset.read_bytes()
    path = "/update" + asset.suffix
    doc = dict(schema=1, platform=platform, version="2.0", releaseTag="v2.0", channel="stable",
               package=dict(format=asset.suffix[1:], size=len(data),
                            sha256=hashlib.sha256(data).hexdigest(), url=f"https://127.0.0.1:{PORT}{path}"))
    raw = json.dumps(doc).encode()
    sig = subprocess.check_output(["openssl", "dgst", "-sha256", "-sign", root / "signing.key"], input=raw)
    if scenario == "signature":
        sig = bytes([sig[0] ^ 1]) + sig[1:]
    if scenario == "digest":
        data = data[:-1] + bytes([data[-1] ^ 1])
    files = {"/feed.json": raw, "/feed.json.sig": sig, path: data}
    hits = []

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path not in files:
                self.send_error(404)
                return
            hits.append(self.path)
            self.send_response(200)
            self.send_header("Content-Length", str(len(files[self.path])))
            self.end_headers()
            self.wfile.write(files[self.path])

    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(root / "server.pem", root / "server.key")
    with http.server.ThreadingHTTPServer(("127.0.0.1", PORT), Handler) as server:
        server.socket = ctx.wrap_socket(server.socket, server_side=True)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield hits
        finally:
            server.shutdown()
            thread.join()


if __name__ == "__main__":
    generate(pathlib.Path(sys.argv[1]))
