// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
"use strict";

// One audio PeerConnection. Transport credentials and Mattermost signaling
// are owned by the native Calls session; this object only handles media.
// The first offer includes both Opus and SCTP, avoiding a second publisher
// offer racing the SFU's existing-track offers on late join.
function createCallsPeer(iceServers = [], silentPlayback = false, notify = null) {
    const pc = new RTCPeerConnection({bundlePolicy: "max-compat", iceServers});
    const channel = pc.createDataChannel("calls-dc");
    const outgoing = [], pendingIce = [], players = [];
    let stream = null;
    let closed = false;
    let muted = false;
    let error = "";
    function reportError(message) {
        if (closed || error) return;
        error = message;
        if (notify) notify("error", message);
    }
    pc.onicecandidate = e => {
        if (closed || !e.candidate) return;
        const candidate = e.candidate.toJSON();
        if (notify) notify("candidate", candidate);
        else outgoing.push(candidate);
    };
    channel.onopen = () => { if (!closed && !error && notify) notify("connected", null); };
    channel.onclose = () => reportError("WebRTC data channel closed");
    channel.onerror = () => reportError("WebRTC data channel failed");
    pc.onconnectionstatechange = () => {
        if (pc.connectionState === "failed") reportError("WebRTC connection failed");
    };
    pc.ontrack = e => {
        if (closed) return;
        const player = document.createElement("audio");
        player.autoplay = true;
        player.muted = silentPlayback;
        player.srcObject = new MediaStream([e.track]);
        document.body.appendChild(player);
        players.push(player);
        player.play().catch(e => reportError(String(e)));
        e.track.addEventListener("ended", () => {
            player.srcObject = null;
            player.remove();
            const index = players.indexOf(player);
            if (index >= 0) players.splice(index, 1);
        }, {once: true});
    };

    async function local(description) {
        await pc.setLocalDescription(description);
        return pc.localDescription.toJSON();
    }
    return {
        start: async () => {
            if (stream || closed) throw new Error("Media peer already started or closed");
            const captured = await navigator.mediaDevices.getUserMedia({
                audio: {echoCancellation: true, noiseSuppression: true, autoGainControl: true}
            });
            if (closed) {
                captured.getTracks().forEach(track => track.stop());
                throw new Error("Media peer closed");
            }
            stream = captured;
            const track = stream.getAudioTracks()[0];
            if (!track || track.readyState !== "live") throw new Error("No live microphone track");
            track.addEventListener("ended", () => reportError("Microphone capture ended"), {once: true});
            track.enabled = !muted;
            const transceiver = pc.addTransceiver(track, {streams: [stream]});
            const opus = RTCRtpSender.getCapabilities("audio").codecs
                .filter(codec => codec.mimeType.toLowerCase() === "audio/opus");
            if (!opus.length) throw new Error("No Opus codec");
            transceiver.setCodecPreferences(opus);
            return local(await pc.createOffer());
        },
        description: async description => {
            await pc.setRemoteDescription(description);
            while (pendingIce.length) await pc.addIceCandidate(pendingIce.shift());
            if (description.type === "offer") return local(await pc.createAnswer());
            return null;
        },
        ice: async candidate => {
            if (pc.remoteDescription) await pc.addIceCandidate(candidate);
            else pendingIce.push(candidate);
        },
        setMuted: value => {
            muted = value;
            if (stream) stream.getAudioTracks().forEach(track => { track.enabled = !muted; });
        },
        state: async () => {
            const stats = await pc.getStats();
            const tracks = [];
            for (const item of stats.values()) {
                if (item.type !== "inbound-rtp" || item.kind !== "audio") continue;
                const codec = stats.get(item.codecId);
                if (!codec || codec.mimeType.toLowerCase() !== "audio/opus") continue;
                const received = Math.min(item.totalSamplesReceived || 0,
                    item.jitterBufferEmittedCount || 0) - (item.concealedSamples || 0);
                if (received >= 9600) tracks.push(String(item.trackIdentifier || item.mid));
            }
            return {dc: channel.readyState, state: pc.signalingState,
                candidates: outgoing.splice(0), tracks: [...new Set(tracks)], error};
        },
        close: () => {
            closed = true;
            const tracks = stream ? stream.getTracks() : [];
            tracks.forEach(track => track.stop());
            for (const player of players) {
                player.pause();
                player.srcObject = null;
                player.remove();
            }
            players.length = 0;
            pc.close();
            return tracks.every(track => track.readyState === "ended")
                && pc.signalingState === "closed";
        }
    };
}
