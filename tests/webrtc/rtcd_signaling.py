#!/usr/bin/python3
"""Shared RTCD test wire client; no dependency on either media engine."""
import base64
import json
import os
from pathlib import Path
import secrets
import threading
import urllib.request

import msgpack
import websocket

RTCD_URL = os.environ.get("RTCD_URL", "http://127.0.0.1:8045")
CLIENT_ID = os.environ.get("RTCD_CLIENT_ID", "matterleast-ci-poc")
SESSION_SUFFIX = os.environ.get("RTCD_SESSION_SUFFIX", "")
CALL_ID = "matterleast-poc-call" + SESSION_SUFFIX
PARTICIPANT = os.environ.get("RTCD_PARTICIPANT", "")
CONFERENCE = bool(PARTICIPANT)
STATE_DIR = Path(os.environ["RTCD_STATE_DIR"]) if CONFERENCE else None
SESSION_ID = "matterleast-poc-session" + SESSION_SUFFIX + ("-" + PARTICIPANT if CONFERENCE else "")
USER_ID = "matterleast-poc-user" + ("-" + PARTICIPANT if CONFERENCE else "")


def encode_message(kind, payload):
    # RTCD's Go ClientMessage.EncodeMsgpack uses EncodeMulti, not an array.
    return msgpack.packb(kind, use_bin_type=True) + msgpack.packb(
        payload, use_bin_type=True
    )


def decode_message(raw):
    unpacker = msgpack.Unpacker(raw=False)
    unpacker.feed(raw)
    items = list(unpacker)
    if len(items) != 2 or not isinstance(items[0], str):
        raise ValueError("invalid RTCD WebSocket frame")
    return items[0], items[1]


def register(client_id):
    key = secrets.token_urlsafe(36)
    request = urllib.request.Request(
        RTCD_URL + "/register",
        data=json.dumps({"clientID": client_id, "authKey": key}).encode("utf-8"),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(request, timeout=10) as response:
        if response.status != 201:
            raise RuntimeError("RTCD registration failed: " + str(response.status))
    return key


class RTCDSignaling:
    def __init__(self):
        self.ws = None
        self.ws_lock = threading.Lock()

    def send(self, kind, payload):
        with self.ws_lock:
            self.ws.send(encode_message(kind, payload), opcode=websocket.ABNF.OPCODE_BINARY)

    def send_rtc(self, rtc_type, data):
        self.send("rtc", {
            "group_id": CLIENT_ID,
            "call_id": CALL_ID,
            "session_id": SESSION_ID,
            "user_id": USER_ID,
            "type": rtc_type,
            "data": json.dumps(data, separators=(",", ":")).encode("utf-8"),
        })

    def connect_rtcd(self):
        auth_key = os.environ.get("RTCD_AUTH_KEY")
        if not auth_key:
            auth_key = register(CLIENT_ID)
            self.log("registered test client")
        else:
            self.log("using shared conference client credentials")

        auth = base64.b64encode((CLIENT_ID + ":" + auth_key).encode()).decode()
        self.ws = websocket.create_connection(
            RTCD_URL.replace("http://", "ws://", 1).replace("https://", "wss://", 1)
            + "/ws",
            timeout=10, header=["Authorization: Basic " + auth],
            enable_multithread=True,
        )
        kind, payload = decode_message(self.ws.recv())
        if kind != "hello" or payload.get("clientID") != CLIENT_ID:
            raise RuntimeError("RTCD hello mismatch: " + repr((kind, payload)))
        self.log("WebSocket authenticated, connID=" + payload.get("connID", "?"))
        self.send("join", {
            "callID": CALL_ID,
            "userID": USER_ID,
            "sessionID": SESSION_ID,
            "channelID": "matterleast-ci",
            "dcSignaling": False,
            "av1Support": False,
        })
        self.log("created RTCD RTC session")



def native_relay(state_dir):
    """Adapt only the RTCD wire protocol to a production Qt CallsHost test.
    The existing webrtcbin conference participant supplies synthetic VP8/Opus.
    stdout is line-delimited JSON; diagnostics and peer output go to stderr.
    """
    import subprocess
    import sys

    global CLIENT_ID, CALL_ID, SESSION_ID, USER_ID
    CLIENT_ID = "matterleast-native-" + secrets.token_hex(8)
    CALL_ID = "matterleast-poc-call-native"
    SESSION_ID = "matterleast-poc-session-native-bob"
    USER_ID = "matterleast-poc-user-bob"
    output_lock = threading.Lock()
    stopping = threading.Event()

    def event(kind, **fields):
        with output_lock:
            print(json.dumps(dict(event=kind, **fields)), flush=True)

    class Relay(RTCDSignaling):
        def log(self, message):
            print("[native-relay] " + message, file=sys.stderr, flush=True)

    relay = Relay()
    peer = None
    reader = None
    try:
        key = register(CLIENT_ID)
        os.environ["RTCD_AUTH_KEY"] = key
        relay.connect_rtcd()

        def receive():
            while not stopping.is_set():
                try:
                    kind, payload = decode_message(relay.ws.recv())
                    if kind == "rtc" and payload["type"] in (1, 2):
                        data = json.loads(payload["data"])
                        if payload["type"] == 1:
                            data.setdefault("type", "candidate")
                        event("rtc", data=data)
                    elif kind == "close":
                        raise RuntimeError("RTCD closed native session")
                except websocket.WebSocketTimeoutException:
                    continue
                except Exception as exc:
                    if not stopping.is_set():
                        event("error", message=str(exc))
                    return

        reader = threading.Thread(target=receive, daemon=True)
        reader.start()
        event("ready")
        for line in sys.stdin:
            message = json.loads(line)
            if message["command"] == "rtc":
                relay.send_rtc(message["type"], message["data"])
            elif message["command"] == "start-peer" and peer is None:
                env = dict(os.environ, RTCD_CLIENT_ID=CLIENT_ID,
                           RTCD_SESSION_SUFFIX="-native", RTCD_PARTICIPANT="alice",
                           RTCD_STATE_DIR=state_dir, RTCD_VIDEO="1", RTCD_NATIVE_RECEIVER="1")
                peer = subprocess.Popen(
                    [sys.executable, str(Path(__file__).with_name("rtcd_webrtcbin_poc.py"))],
                    env=env, stdout=sys.stderr, stderr=sys.stderr)
            else:
                raise ValueError("unexpected native relay command")
    except Exception as exc:
        event("error", message=str(exc))
        return 1
    finally:
        stopping.set()
        if relay.ws:
            relay.ws.close()
        if peer is not None:
            if peer.poll() is None:
                peer.terminate()
            try:
                peer.wait(timeout=3)
            except subprocess.TimeoutExpired:
                peer.kill()
                peer.wait()
        if reader is not None:
            reader.join(timeout=1)
    return 0


if __name__ == "__main__":
    import sys
    if len(sys.argv) != 3 or sys.argv[1] != "--native-relay":
        raise SystemExit("usage: rtcd_signaling.py --native-relay STATE_DIR")
    sys.exit(native_relay(sys.argv[2]))
