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

