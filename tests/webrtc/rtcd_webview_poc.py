#!/usr/bin/python3
"""Android late-join participant for the existing RTCD conference test."""
import json
import os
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
        self.published = False
        self.server_offers = []
        self.server_answers = 0
        self.video = os.environ.get("RTCD_VIDEO", "0") == "1"
        self.video_stream = ""
        self.camera_state = None
        self.camera_prepared = False
        self.camera_switch_requested = False
        self.camera_reopen_requested = False
        self.presentation_paused_at = None
        self.presentation_resuming = False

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
                if not self.published:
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
            if self.video:
                self.evaluate("""window.rtcdEvents = [];
                    window.rtcdPeer = createCallsPeer([], true, (type, value) => {
                        if (type === 'videoFrame') value = {mid: value.mid, nonempty: !!value.jpeg};
                        rtcdEvents.push({type, value});
                    }, true); true""")
            else:
                self.evaluate("window.rtcdPeer = createCallsPeer([], true); true")
            # Capture and prepare the initial offer before joining RTCD:
            # permission dialogs must not consume its join SDP deadline.
            offer = self.invoke("start")
            self.connect_rtcd()
            self.ws.settimeout(0.1)
            self.description(offer)
            deadline = time.monotonic() + (150 if self.video else 90)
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
                if self.video:
                    events = self.evaluate("rtcdEvents.splice(0)")
                    for event in events:
                        kind, value = event["type"], event["value"]
                        if kind == "candidate":
                            self.send_rtc(1, value)
                        elif kind == "videoStream":
                            self.video_stream = value
                            if not value:
                                raise RuntimeError("Android video transceiver has no MSID")
                        elif kind == "camera":
                            if value["error"]:
                                raise RuntimeError("Android camera: " + value["error"])
                            self.camera_state = value["enabled"]
                        elif kind == "cameraSwitched":
                            self.mark("camera-switched")
                        elif kind == "videoFrame" and value["nonempty"]:
                            if self.presentation_paused_at is not None and not self.presentation_resuming:
                                raise RuntimeError("Video frame copied while presentation paused")
                            if value["mid"] != "#local":
                                self.mark("video-received")
                                if self.presentation_resuming:
                                    self.mark("presentation-resumed")
                    if self.requested("presentation-pause") and self.presentation_paused_at is None:
                        # Pause and discard already queued preview frames atomically
                        # on the WebView JS thread; keep signaling/camera events.
                        self.evaluate("""rtcdPeer.setVideoFrames(false);
                            rtcdEvents = rtcdEvents.filter(e => e.type !== 'videoFrame'); true""")
                        self.presentation_paused_at = time.monotonic()
                    if (self.presentation_paused_at is not None and
                            time.monotonic() - self.presentation_paused_at >= 1.0):
                        self.mark("presentation-paused")
                    if self.requested("presentation-resume") and not self.presentation_resuming:
                        self.presentation_resuming = True
                        self.invoke("setVideoFrames", True)
                    if self.requested("video-prepare") and not self.camera_prepared:
                        if not self.video_stream:
                            raise RuntimeError("camera has no negotiated stream identity")
                        self.invoke("setCamera", True)
                        self.camera_prepared = True
                    if self.camera_prepared and self.camera_state is True and not self.requested("camera-ready"):
                        if state["cameraPublishing"] or state["videoPacketsSent"]:
                            raise RuntimeError("Camera RTP sent before video_on authorization")
                        self.mark("camera-ready")
                    if self.requested("video-on") and not self.requested("camera-publishing"):
                        if self.camera_state is not True:
                            raise RuntimeError("camera capture was not confirmed")
                        self.send_rtc(9, {"videoStreamID": self.video_stream})
                        (STATE_DIR / (PARTICIPANT + "-camera-stream")).write_text(self.video_stream)
                        # The production client waits for the Mattermost video_on
                        # echo. Here the RTCD internal API has no such echo.
                        self.mark("camera-publishing")
                    if self.requested("camera-publishing") and self.requested("publish-ack") and not self.requested("camera-published"):
                        self.invoke("publishCamera", True)
                        self.mark("camera-published")
                    if self.requested("switch-camera") and not self.camera_switch_requested:
                        self.invoke("switchCamera")
                        self.camera_switch_requested = True
                    if self.requested("video-off") and not self.requested("camera-off"):
                        self.invoke("setCamera", False)
                        self.send_rtc(10, {})
                        stopped = self.invoke("state")
                        if stopped["cameraLive"] or stopped["cameraPublishing"]:
                            raise RuntimeError("Camera still live after disable")
                        self.mark("camera-off")
                    if self.requested("video-on-again") and not self.camera_reopen_requested:
                        self.invoke("setCamera", True)
                        self.camera_reopen_requested = True
                    if self.camera_reopen_requested and self.camera_state is True and not self.requested("camera-reopened"):
                        # RTCD retains the registered stream ID on VideoOff.
                        self.send_rtc(9, {"videoStreamID": self.video_stream})
                        self.invoke("publishCamera", True)
                        self.mark("camera-reopened")
                for count in range(1, len(state["tracks"]) + 1):
                    self.mark("remote-%d" % count)
                if (self.requested("finish") and self.published and self.server_answers
                        and state["dc"] == "open" and len(state["tracks"]) >= 2):
                    if not self.evaluate("window.__rtcdDone = rtcdPeer.close()"):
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
