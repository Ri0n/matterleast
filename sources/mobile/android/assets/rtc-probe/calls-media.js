// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
"use strict";

// One PeerConnection for audio and incoming video. Credentials and signaling
// are owned by the native Calls session; this object only handles media.
// The first offer includes both Opus and SCTP, avoiding a second publisher
// offer racing the SFU's existing-track offers on late join.
function createCallsPeer(iceServers = [], silentPlayback = false, notify = null, enableVideo = false) {
    const pc = new RTCPeerConnection({bundlePolicy: "max-compat", iceServers});
    const channel = pc.createDataChannel("calls-dc");
    const outgoing = [], pendingIce = [], players = [], videos = [];
    // This bounded CPU copy is an initial Qt-rendered video path, not a
    // zero-copy renderer. Do not copy frames while the Activity is hidden.
    const canvas = document.createElement("canvas");
    let videoFrames = true, videoTimer = null, videoIndex = 0;
    function updateVideoTimer() {
        if (videoTimer !== null) {
            clearInterval(videoTimer);
            videoTimer = null;
        }
        if (!notify || !videoFrames || closed || !videos.length) return;
        // At most one frame per tick across all participants.
        videoTimer = setInterval(() => {
            const entry = videos[videoIndex++ % videos.length];
            if (!entry || entry.track.muted || entry.track.readyState !== "live") return;
            const video = entry.player;
            const mid = entry.transceiver.mid;
            if (!mid || video.readyState < 2 || !video.videoWidth || !video.videoHeight
                    || video.currentTime === entry.lastTime) return;
            entry.lastTime = video.currentTime;
            // Screen text needs more detail than camera thumbnails; retain
            // the existing encoded payload and sampling rate limits.
            const maxExtent = entry.track.id.startsWith("screen_") ? 1280 : 640;
            const scale = Math.min(1, maxExtent / Math.max(video.videoWidth, video.videoHeight));
            canvas.width = Math.max(1, Math.round(video.videoWidth * scale));
            canvas.height = Math.max(1, Math.round(video.videoHeight * scale));
            const context = canvas.getContext("2d");
            if (!context) return;
            context.drawImage(video, 0, 0, canvas.width, canvas.height);
            const encoded = canvas.toDataURL("image/jpeg", 0.7).split(",")[1];
            if (encoded && encoded.length <= 350000) notify("videoFrame", {mid, jpeg: encoded});
        }, 100);
    }
    function clearVideo(entry) {
        if (notify && entry.transceiver.mid)
            notify("videoFrame", {mid: entry.transceiver.mid, jpeg: ""});
    }
    let camera = null, cameraSender = null, cameraPreview = null;
    let cameraGeneration = 0, facing = "user", cameraPublished = false;
    let cameraAllowed = true;
    const cameraStream = new MediaStream();
    function cameraEvent(enabled, error = "") {
        if (notify && !closed) notify("camera", {enabled, error});
    }
    async function stopCamera(report = true, reason = "") {
        ++cameraGeneration;
        cameraPublished = false;
        const track = camera;
        camera = null;
        if (track) track.stop();
        if (cameraPreview) {
            const index = videos.indexOf(cameraPreview);
            if (index >= 0) videos.splice(index, 1);
            cameraPreview.player.srcObject = null;
            cameraPreview.player.remove();
            cameraPreview = null;
        }
        updateVideoTimer();
        if (notify && !closed) notify("videoFrame", {mid: "#local", jpeg: ""});
        if (cameraSender) {
            try { await cameraSender.replaceTrack(null); } catch (_) {}
        }
        if (report) cameraEvent(false, reason);
    }
    async function captureCamera(nextFacing, switching = false) {
        if (!cameraSender || closed || !cameraAllowed) return;
        const generation = ++cameraGeneration;
        const wasPublishing = cameraPublished;
        const old = camera;
        if (old) old.stop(); // Some phones cannot open both cameras simultaneously.
        try {
            const capture = await navigator.mediaDevices.getUserMedia({
                video: {facingMode: {ideal: nextFacing}, width: {ideal: 640},
                    height: {ideal: 480}, frameRate: {ideal: 15, max: 30}},
                audio: false
            });
            const track = capture.getVideoTracks()[0];
            if (closed || !cameraAllowed || generation !== cameraGeneration || !track
                    || track.readyState !== "live") {
                capture.getTracks().forEach(t => t.stop());
                if (!closed && generation === cameraGeneration) await stopCamera(true, "No live camera track");
                return;
            }
            camera = track;
            facing = track.getSettings().facingMode || nextFacing;
            track.addEventListener("ended", () => {
                if (camera === track && generation === cameraGeneration) void stopCamera(true, "Camera capture ended");
            }, {once: true});
            if (!cameraPreview) {
                const player = document.createElement("video");
                player.muted = true;
                player.playsInline = true;
                player.autoplay = true;
                document.body.appendChild(player);
                cameraPreview = {player, track, transceiver: {mid: "#local"}, lastTime: -1};
                videos.push(cameraPreview);
            }
            cameraPreview.track = track;
            cameraPreview.lastTime = -1;
            cameraPreview.player.srcObject = capture;
            cameraPreview.player.play().catch(() => {});
            updateVideoTimer();
            // First publication is gated by the shared session's server echo.
            // Switching an already published camera retains the sender/MSID.
            if (switching && wasPublishing) await cameraSender.replaceTrack(track);
            if (generation !== cameraGeneration || closed || !cameraAllowed) return;
            if (!switching) cameraEvent(true);
            else if (notify) notify("cameraSwitched", facing);
        } catch (error) {
            if (generation === cameraGeneration && !closed)
                await stopCamera(true, String(error));
        }
    }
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
    channel.binaryType = "arraybuffer";
    channel.onmessage = event => {
        if (!notify || closed || !(event.data instanceof ArrayBuffer)) return;
        const bytes = new Uint8Array(event.data);
        if (bytes.length < 2 || bytes.length > 65536
            || (bytes[0] !== 9 && !(bytes[0] === 0xcc && bytes[1] === 9))) return;
        let binary = "";
        for (let i = 0; i < bytes.length; i += 8192)
            binary += String.fromCharCode(...bytes.subarray(i, i + 8192));
        notify("mediaMap", btoa(binary));
    };
    channel.onopen = () => { if (!closed && !error && notify) notify("connected", null); };
    channel.onclose = () => reportError("WebRTC data channel closed");
    channel.onerror = () => reportError("WebRTC data channel failed");
    pc.onconnectionstatechange = () => {
        if (pc.connectionState === "failed") reportError("WebRTC connection failed");
    };
    pc.ontrack = e => {
        if (closed) return;
        const isVideo = e.track.kind === "video";
        const player = document.createElement(isVideo ? "video" : "audio");
        player.autoplay = true;
        player.muted = isVideo || silentPlayback;
        if (isVideo) player.playsInline = true;
        player.srcObject = new MediaStream([e.track]);
        document.body.appendChild(player);
        players.push(player);
        player.play().catch(error => {
            if (!isVideo) reportError(String(error));
        });
        const entry = isVideo ? {player, track: e.track, transceiver: e.transceiver, lastTime: -1} : null;
        if (entry) {
            videos.push(entry);
            e.track.addEventListener("mute", () => clearVideo(entry));
            updateVideoTimer();
        }
        e.track.addEventListener("ended", () => {
            if (entry) {
                clearVideo(entry);
                const videoIndex = videos.indexOf(entry);
                if (videoIndex >= 0) videos.splice(videoIndex, 1);
                updateVideoTimer();
            }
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
            if (enableVideo) {
                const vp8 = RTCRtpSender.getCapabilities("video")?.codecs.filter(
                    codec => codec.mimeType.toLowerCase() === "video/vp8") || [];
                if (vp8.length) {
                    const video = pc.addTransceiver("video", {direction: "sendrecv", streams: [cameraStream]});
                    video.setCodecPreferences(vp8);
                    cameraSender = video.sender;
                }
            }
            const offer = await local(await pc.createOffer());
            if (cameraSender && notify) {
                // RTCD matches video_on to the SDP stream ID. Never advertise
                // camera availability if Chromium omitted the reserved MSID.
                const section = offer.sdp.split(/(?=^m=)/m).find(s => s.startsWith("m=video "));
                const match = section && section.match(/^a=msid:([^\s]+)/m);
                notify("videoStream", match && match[1] === cameraStream.id ? match[1] : "");
            }
            return offer;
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
        setVideoFrames: value => {
            if (videoFrames === value) return;
            videoFrames = value;
            updateVideoTimer();
        },
        setCameraAllowed: value => {
            if (cameraAllowed === value) return;
            cameraAllowed = value;
            if (!value) return stopCamera();
        },
        setCamera: async value => {
            if (!value) return stopCamera();
            if (!camera && cameraAllowed) await captureCamera(facing);
        },
        publishCamera: async value => {
            if (!cameraSender) return;
            cameraPublished = !!value && !!camera && cameraAllowed;
            try {
                await cameraSender.replaceTrack(cameraPublished ? camera : null);
            } catch (error) {
                await stopCamera(true, String(error));
            }
        },
        switchCamera: async () => {
            if (camera && cameraPublished && cameraAllowed)
                await captureCamera(facing === "user" ? "environment" : "user", true);
        },
        state: async () => {
            const stats = await pc.getStats();
            const tracks = [];
            let videoPacketsSent = 0;
            for (const item of stats.values()) {
                if (item.type === "outbound-rtp" && item.kind === "video")
                    videoPacketsSent += item.packetsSent || 0;
                if (item.type !== "inbound-rtp" || item.kind !== "audio") continue;
                const codec = stats.get(item.codecId);
                if (!codec || codec.mimeType.toLowerCase() !== "audio/opus") continue;
                const received = Math.min(item.totalSamplesReceived || 0,
                    item.jitterBufferEmittedCount || 0) - (item.concealedSamples || 0);
                if (received >= 9600) tracks.push(String(item.trackIdentifier || item.mid));
            }
            return {dc: channel.readyState, state: pc.signalingState,
                candidates: outgoing.splice(0), tracks: [...new Set(tracks)], error,
                videoPacketsSent, cameraLive: !!camera && camera.readyState === "live",
                cameraPublishing: cameraPublished};
        },
        close: () => {
            closed = true;
            updateVideoTimer();
            videos.length = 0;
            ++cameraGeneration;
            cameraAllowed = false;
            const tracks = stream ? stream.getTracks() : [];
            if (camera) tracks.push(camera);
            camera = null;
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
