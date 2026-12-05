#!/usr/bin/python3
"""Android late-join participant for the existing RTCD conference test."""
import json
import os
from pathlib import Path
import sys
import time
import urllib.request

import websocket

from rtcd_signaling import RTCDSignaling, PARTICIPANT, STATE_DIR, decode_message


class WebViewPeer(RTCDSignaling):
    def __init__(self):
        super().__init__()
        self.cdp = None
        self.next_id = 0
        self.marked = set()
        self.offering = False
        self.publishing = False
        self.published = False
        self.server_offers = []
        self.server_answers = 0

    def log(self, message):
        print("[rtcd-webview] " + message, flush=True)

    def mark(self, state):
        if state not in self.marked:
            self.marked.add(state)
            (STATE_DIR / (PARTICIPANT + "-" + state)).touch()

    def requested(self, state):
        return (STATE_DIR / (PARTICIPANT + "-" + state)).exists()

    def evaluate(self, expression):
        self.next_id += 1
        self.cdp.send(json.dumps({"id": self.next_id, "method": "Runtime.evaluate",
            "params": {"expression": expression, "awaitPromise": True, "returnByValue": True}}))
        while True:
            reply = json.loads(self.cdp.recv())
            if reply.get("id") == self.next_id:
                if "error" in reply or "exceptionDetails" in reply.get("result", {}):
                    raise RuntimeError("WebView JavaScript: " + repr(reply))
                return reply["result"]["result"].get("value")

    def invoke(self, method, *arguments):
        return self.evaluate("rtcdPeer." + method + "(" +
                             ",".join(json.dumps(arg) for arg in arguments) + ")")

    def description(self, description):
        self.log("sending SDP " + description["type"])
        self.send_rtc(2, description)
        self.offering = description["type"] == "offer"

    def receive(self, kind, payload):
        if kind == "close":
            raise RuntimeError("RTCD closed session: " + repr(payload))
        if kind != "rtc":
            return
        data = json.loads(payload["data"])
        if payload["type"] == 1:
            candidate = data.get("candidate", data)
            if isinstance(candidate, str):
                candidate = data
            if candidate.get("candidate"):
                self.invoke("ice", candidate)
        elif payload["type"] == 2:
            if data["type"] == "offer":
                self.server_offers.append(data)
            elif data["type"] == "answer":
                self.invoke("description", data)
                self.offering = False
                if self.publishing:
                    self.published = True
                    self.mark("publishing")
            else:
                raise RuntimeError("Unexpected RTCD SDP type")

    def run(self):
        try:
            port = int(os.environ["RTCD_WEBVIEW_PORT"])
            with urllib.request.urlopen("http://127.0.0.1:%d/json" % port, timeout=5) as response:
                pages = json.load(response)
            page = next(p for p in pages if p.get("url") ==
                        "https://appassets.androidplatform.net/rtc-probe/index.html")
            self.cdp = websocket.create_connection(page["webSocketDebuggerUrl"],
                                                   timeout=15, suppress_origin=True)
            self.evaluate(Path(__file__).with_name("rtcd_webview_peer.js").read_text())
            self.connect_rtcd()
            self.ws.settimeout(0.1)
            self.description(self.invoke("offer"))
            deadline = time.monotonic() + 90
            while time.monotonic() < deadline:
                try:
                    frame = self.ws.recv()
                    if not frame:
                        raise RuntimeError("RTCD closed WebSocket")
                    self.receive(*decode_message(frame))
                except websocket.WebSocketTimeoutException:
                    pass
                if not self.offering and self.server_offers:
                    self.description(self.invoke("description", self.server_offers.pop(0)))
                    self.server_answers += 1
                    self.log("answered RTCD-initiated offer #%d" % self.server_answers)
                state = self.invoke("state")
                if state["error"]:
                    raise RuntimeError(state["error"])
                for candidate in state["candidates"]:
                    self.send_rtc(1, candidate)
                if state["dc"] == "open":
                    self.mark("dc-ready")
                    if (self.requested("publish") and not self.publishing
                            and not self.offering and not self.server_offers
                            and state["state"] == "stable"):
                        self.publishing = True
                        self.log("publishing microphone after incoming-track negotiation")
                        self.description(self.invoke("publish"))
                for count in range(1, len(state["tracks"]) + 1):
                    self.mark("remote-%d" % count)
                if (self.requested("finish") and self.published and self.server_answers
                        and state["dc"] == "open" and len(state["tracks"]) >= 2):
                    if not self.invoke("close"):
                        raise RuntimeError("WebView capture/peer cleanup failed")
                    self.log("PASS conference %s: 2 independent remote Opus tracks" % PARTICIPANT)
                    return 0
            raise TimeoutError("WebView conference timed out")
        except Exception as exc:
            self.log("FAIL: " + repr(exc))
            return 1
        finally:
            if self.ws:
                self.ws.close()
            if self.cdp:
                self.cdp.close()


if __name__ == "__main__":
    sys.exit(WebViewPeer().run())
