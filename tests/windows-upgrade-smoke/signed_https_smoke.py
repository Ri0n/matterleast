#!/usr/bin/env python3
"""Real loopback HTTPS + signed JSON + ZIP integration smoke.

Runs the production WindowsUpdateController, ZIP installer and RSA verifier
against an ephemeral TLS service. No private release keys are used.
"""
import argparse
import hashlib
import http.server
import io
import json
import os
from pathlib import Path
import shutil
import ssl
import subprocess
import tempfile
import threading
import time
import zipfile


IDENTITY = "nightly-20261029-012345-a743adbc1dfb"


def run(*args):
    result = subprocess.run(list(map(str, args)), capture_output=True, text=True,
                            timeout=60)
    if result.returncode:
        print(result.stdout, result.stderr, flush=True)
        result.check_returncode()


def fixture_zip(build):
    buffer = io.BytesIO()
    base = f"MatterLeast/versions/{IDENTITY}/MatterLeast/bin/"
    with zipfile.ZipFile(buffer, "w", zipfile.ZIP_DEFLATED) as z:
        z.write(build / "MatterLeastLauncher.exe", "MatterLeast/MatterLeastLauncher.exe")
        z.write(build / "update-good-stub.exe", base + "matterleast.exe")
        z.write(build / "MatterLeastUpdater.exe", base + "MatterLeastUpdater.exe")
        # Enough incompressible bytes for the 1024-byte minimum manifest size.
        z.writestr(base + "Qt6Core.dll", os.urandom(8192))
    return buffer.getvalue()


def write_fixtures(folder, port, signing_key, build):
    raw_zip = fixture_zip(build)
    payloads = {}
    for scenario in ("valid", "tampered", "bad-signature", "missing-signature", "bad-zip"):
        manifest = {
            "schema": 1, "platform": "windows-x64", "channel": "nightly",
            "version": "2.0", "releaseTag": "updates-nightly",
            "buildId": IDENTITY, "minimumLauncherProtocol": 1,
            "package": {"format": "portable-zip",
                        "url": f"https://127.0.0.1:{port}/{scenario}/package.zip",
                        "sha256": hashlib.sha256(raw_zip).hexdigest(),
                        "size": len(raw_zip)},
        }
        raw = json.dumps(manifest, separators=(",", ":")).encode("utf-8")
        json_path = folder / (scenario + ".json")
        json_path.write_bytes(raw)
        signature_path = folder / (scenario + ".sig")
        run("openssl", "dgst", "-sha256", "-sign", signing_key,
            "-out", signature_path, json_path)
        sig = signature_path.read_bytes()
        if scenario == "tampered":
            # Byte-level post-signing modification, while JSON stays valid.
            raw = raw.replace(b'"version":"2.0"', b'"version":"3.0"')
        elif scenario == "bad-signature":
            sig = bytes([sig[0] ^ 1]) + sig[1:]
        payloads[f"/{scenario}/windows-x64.json"] = raw
        if scenario != "missing-signature":
            payloads[f"/{scenario}/windows-x64.json.sig"] = sig
        payloads[f"/{scenario}/package.zip"] = (
            raw_zip if scenario != "bad-zip" else raw_zip[:-1] + bytes([raw_zip[-1] ^ 1]))
    return payloads


def wait_for(predicate, description, timeout=30):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            if predicate():
                return
        except (FileNotFoundError, PermissionError):
            # Native marker/pointer files may be briefly locked while written.
            pass
        time.sleep(0.1)
    raise AssertionError(f"Timed out: {description}")


def launch_saved_link(shortcut, marker, identity):
    marker.unlink(missing_ok=True)
    # Ask the real Windows Shell to execute the same .lnk before and after
    # updating. The link carries a marker argument (including spaces).
    os.startfile(str(shortcut))
    wait_for(lambda: marker.is_file()
             and marker.read_bytes() == identity.encode("utf-16-le"),
             f"shortcut launched {identity}")


def test_case(root, scenario, expected, probe, cert, pubkey, port, hits):
    install = root / ("install-" + scenario)
    binary = install / "versions" / "v1.0" / "MatterLeast" / "bin"
    binary.mkdir(parents=True)
    build = probe.parent
    launcher = install / "MatterLeastLauncher.exe"
    shutil.copy2(build / "MatterLeastLauncher.exe", launcher)
    shutil.copy2(build / "MatterLeastUpdater.exe", binary / "MatterLeastUpdater.exe")
    (install / "current.version").write_text("v1.0", encoding="utf-8")
    shortcut = install / "Saved MatterLeast.lnk"
    marker = install / "launch identity.txt"
    if scenario == "valid":
        shutil.copy2(build / "update-good-stub.exe", binary / "matterleast.exe")
        run(build / "update-shell-identity-smoke.exe", launcher, shortcut, marker)
        launch_saved_link(shortcut, marker, "v1.0")
        # The stub closes its marker just before process exit. On Windows the
        # executable may still be mapped for a moment; wait for replacement.
        def replace_old_stub():
            try:
                shutil.copy2(probe, binary / "matterleast.exe")
                return True
            except PermissionError:
                return False
        wait_for(replace_old_stub, "old runtime exited")
        saved_link = shortcut.read_bytes()
    else:
        shutil.copy2(probe, binary / "matterleast.exe")
    env = dict(os.environ,
               MATTERLEAST_SIGNED_SMOKE_URL=(
                   f"https://127.0.0.1:{port}/{scenario}/windows-x64.json"),
               MATTERLEAST_SIGNED_SMOKE_PUBLIC_KEY=str(pubkey),
               MATTERLEAST_SIGNED_SMOKE_TLS_CERT=str(cert),
               MATTERLEAST_SIGNED_SMOKE_EXPECT=expected)
    output = subprocess.run([str(binary / "matterleast.exe")], env=env,
                            capture_output=True, text=True, timeout=100)
    print(f"{scenario}: exit={output.returncode}\n{output.stdout}\n{output.stderr}", flush=True)
    if output.returncode:
        raise AssertionError(f"Signed test {scenario} failed (exit {output.returncode})")
    package_path = f"/{scenario}/package.zip"
    expected_hits = 1 if scenario in ("valid", "bad-zip") else 0
    if hits.count(package_path) != expected_hits:
        raise AssertionError(
            f"{scenario}: expected {expected_hits} ZIP request(s), got {hits.count(package_path)}")
    if scenario == "valid" and not (
        install / "versions" / IDENTITY / "MatterLeast" / "bin" / "matterleast.exe"
    ).is_file():
        raise AssertionError("A signed and verified ZIP wasn't prepared")
    if scenario == "valid":
        pointer = install / "current.version"
        prepared = install / "staging" / "prepared.json"
        wait_for(lambda: pointer.read_text(encoding="utf-8").strip() == IDENTITY
                 and not prepared.exists(), "native switch and successful startup")
        assert (install / "previous.version").read_text(encoding="utf-8").strip() == "v1.0"
        assert shortcut.read_bytes() == saved_link, "Update modified the saved shortcut"
        launch_saved_link(shortcut, marker, IDENTITY)
        print("PASS: unchanged ShellLink launches the new version after signed HTTPS update",
              flush=True)
    print(f"PASS {scenario}: ZIP GETs={expected_hits}", flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--probe", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="matterleast-signed-") as temp:
        root = Path(temp)
        signing_key = root / "signing-private.pem"
        public_key = root / "signing-public.pem"
        cert_key = root / "tls-key.pem"
        cert = root / "tls-cert.pem"
        run("openssl", "genpkey", "-algorithm", "RSA", "-pkeyopt",
            "rsa_keygen_bits:3072", "-out", signing_key)
        run("openssl", "pkey", "-in", signing_key, "-pubout", "-out", public_key)
        run("openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
            "-keyout", cert_key, "-out", cert, "-days", "1", "-subj", "/CN=127.0.0.1",
            "-addext", "subjectAltName=IP:127.0.0.1")
        hits = []
        payloads = {}

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                hits.append(self.path)
                body = payloads.get(self.path)
                if body is None:
                    self.send_error(404, "fixture intentionally missing")
                    return
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Cache-Control", "no-store")
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, fmt, *items):
                print("HTTPS:", fmt % items, flush=True)

        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        port = server.server_port
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(certfile=cert, keyfile=cert_key)
        server.socket = ctx.wrap_socket(server.socket, server_side=True)
        payloads.update(write_fixtures(root, port, signing_key, args.probe.resolve().parent))
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            for scenario, expected in (
                ("valid", "apply"), ("tampered", "signature"),
                ("bad-signature", "signature"),
                ("missing-signature", "metadata"),
                ("bad-zip", "sha"),
            ):
                test_case(root, scenario, expected, args.probe.resolve(),
                          cert, public_key, port, hits)
        finally:
            server.shutdown()
            server.server_close()


if __name__ == "__main__":
    main()
