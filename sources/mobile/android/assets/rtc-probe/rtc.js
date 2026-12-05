// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
"use strict";

const ui = Object.fromEntries(["audio", "video", "stop", "mute", "listen", "remote", "status", "stats"]
    .map(id => [id, document.getElementById(id)]));
let current = null;

function log(message) {
    ui.status.textContent = message;
    console.info(message);
}

function setRunning(running) {
    ui.audio.disabled = ui.video.disabled = running;
    ui.stop.disabled = !running;
    ui.mute.disabled = ui.listen.disabled = !running;
    ui.mute.textContent = "Mute microphone";
    ui.listen.textContent = "Listen (headphones)";
}

function stop(message = "Stopped") {
    const session = current;
    current = null;
    if (session) {
        clearInterval(session.timer);
        clearTimeout(session.deadline);
        if (session.stream)
            session.stream.getTracks().forEach(track => track.stop());
        session.a?.close();
        session.b?.close();
    }
    ui.remote.srcObject = null;
    ui.remote.muted = true;
    setRunning(false);
    log(message);
}

function assertCurrent(session) {
    if (current !== session)
        throw new Error("Stopped");
}

// Wait for complete candidates, then transfer SDP in-process. Production
// integration will pass descriptions and candidates through the existing
// Mattermost Calls signaling, not this loopback transport.
async function gather(pc) {
    if (pc.iceGatheringState === "complete")
        return;
    await new Promise((resolve, reject) => {
        const done = () => {
            if (pc.iceGatheringState !== "complete")
                return;
            clearTimeout(timeout);
            pc.removeEventListener("icegatheringstatechange", done);
            resolve();
        };
        const timeout = setTimeout(() => {
            pc.removeEventListener("icegatheringstatechange", done);
            reject(new Error("ICE gathering timed out"));
        }, 10000);
        pc.addEventListener("icegatheringstatechange", done);
        done();
    });
}

async function stats(session) {
    const [outgoing, incoming] = await Promise.all([session.a.getStats(), session.b.getStats()]);
    if (current !== session)
        return;
    const totals = { audioSent: 0, audioReceived: 0, videoSent: 0, videoReceived: 0, framesDecoded: 0 };
    for (const item of outgoing.values()) {
        if (item.type === "outbound-rtp") {
            if (item.kind === "audio") totals.audioSent += item.bytesSent || 0;
            if (item.kind === "video") totals.videoSent += item.bytesSent || 0;
        }
    }
    for (const item of incoming.values()) {
        if (item.type === "inbound-rtp") {
            if (item.kind === "audio") totals.audioReceived += item.bytesReceived || 0;
            if (item.kind === "video") {
                totals.videoReceived += item.bytesReceived || 0;
                totals.framesDecoded += item.framesDecoded || 0;
            }
        }
    }
    const ok = session.a.connectionState === "connected" && session.b.connectionState === "connected"
        && session.pong && totals.audioSent > 0 && totals.audioReceived > 0
        && (!session.video || totals.videoSent > 0 && totals.framesDecoded > 0);
    ui.stats.textContent = [
        "Peer A / B: " + session.a.connectionState + " / " + session.b.connectionState,
        "ICE: " + session.a.iceConnectionState + " / " + session.b.iceConnectionState,
        "Data channel echo: " + (session.pong ? "OK" : "waiting"),
        "Audio bytes TX / RX: " + totals.audioSent + " / " + totals.audioReceived,
        "Video bytes TX / RX: " + totals.videoSent + " / " + totals.videoReceived,
        "Decoded frames: " + totals.framesDecoded
    ].join("\n");
    if (ok && !session.passed) {
        session.passed = true;
        clearTimeout(session.deadline);
        log("PASS: connected, RTP flowing, data channel echo received."
            + (session.video ? " Video decoded." : ""));
    }
}

async function start(video) {
    if (current)
        return;
    const session = { video, pong: false, passed: false };
    current = session;
    setRunning(true);
    ui.stats.textContent = "";
    log("Requesting " + (video ? "microphone and camera" : "microphone") + "…");
    try {
        const stream = await navigator.mediaDevices.getUserMedia({
            audio: { echoCancellation: true, noiseSuppression: true, autoGainControl: true },
            video: video ? { width: { ideal: 640 }, height: { ideal: 360 } } : false
        });
        if (current !== session) {
            stream.getTracks().forEach(track => track.stop());
            return;
        }
        session.stream = stream;
        session.a = new RTCPeerConnection({ iceServers: [] });
        session.b = new RTCPeerConnection({ iceServers: [] });
        const a = session.a, b = session.b;
        stream.getTracks().forEach(track => a.addTrack(track, stream));
        const remote = new MediaStream();
        ui.remote.srcObject = remote;
        b.ontrack = event => {
            if (current !== session) return;
            remote.addTrack(event.track);
            ui.remote.play().catch(() => {});
        };
        const channel = a.createDataChannel("probe");
        b.ondatachannel = event => {
            event.channel.onmessage = message => event.channel.send(message.data);
        };
        channel.onopen = () => channel.send("ping");
        channel.onmessage = event => { session.pong = event.data === "ping"; };
        const checkFailure = () => {
            if (current === session && (a.connectionState === "failed" || b.connectionState === "failed"))
                stop("FAIL: peer connection failed");
        };
        a.onconnectionstatechange = b.onconnectionstatechange = checkFailure;
        log("Negotiating local peers…");
        await a.setLocalDescription(await a.createOffer());
        await gather(a);
        assertCurrent(session);
        await b.setRemoteDescription(a.localDescription);
        await b.setLocalDescription(await b.createAnswer());
        await gather(b);
        assertCurrent(session);
        await a.setRemoteDescription(b.localDescription);
        assertCurrent(session);
        session.timer = setInterval(() => stats(session).catch(error => {
            if (current === session) stop("FAIL: " + error.message);
        }), 1000);
        session.deadline = setTimeout(() => {
            if (current === session && !session.passed)
                stop("FAIL: transport/statistics timeout");
        }, 25000);
    } catch (error) {
        if (current === session)
            stop("FAIL: " + error.name + ": " + error.message);
    }
}

ui.audio.onclick = () => start(false);
ui.video.onclick = () => start(true);
ui.stop.onclick = () => stop();
ui.mute.onclick = () => {
    const track = current?.stream?.getAudioTracks()[0];
    if (track) {
        track.enabled = !track.enabled;
        ui.mute.textContent = track.enabled ? "Mute microphone" : "Unmute microphone";
    }
};
ui.listen.onclick = () => {
    ui.remote.muted = !ui.remote.muted;
    ui.listen.textContent = ui.remote.muted ? "Listen (headphones)" : "Silence playback";
    if (!ui.remote.muted) ui.remote.play().catch(error => log(error.message));
};
window.addEventListener("pagehide", () => stop());
if (!window.isSecureContext || !navigator.mediaDevices?.getUserMedia || !window.RTCPeerConnection) {
    setRunning(false);
    ui.audio.disabled = ui.video.disabled = true;
    log("FAIL: secure context, getUserMedia or RTCPeerConnection unavailable");
} else {
    log("Ready: secure context and WebRTC APIs available");
}
