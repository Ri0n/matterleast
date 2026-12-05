// SPDX-License-Identifier: MIT
// Test-only WebView media adapter. RTCD wire signaling stays in Python.
window.rtcdPeer = (() => {
    const pc = new RTCPeerConnection({bundlePolicy: "max-compat", iceServers: []});
    const channel = pc.createDataChannel("calls-dc");
    const outgoing = [], pendingIce = [], players = [];
    let stream = null;
    let error = "";
    pc.onicecandidate = e => { if (e.candidate) outgoing.push(e.candidate.toJSON()); };
    pc.onconnectionstatechange = () => {
        if (pc.connectionState === "failed") error = "WebRTC connection failed";
    };
    pc.ontrack = e => {
        const player = document.createElement("audio");
        player.autoplay = true;
        player.muted = true;
        player.srcObject = new MediaStream([e.track]);
        document.body.appendChild(player);
        players.push(player);
        player.play().catch(e => { error = String(e); });
    };

    async function local(description) {
        await pc.setLocalDescription(description);
        return pc.localDescription.toJSON();
    }
    return {
        offer: async () => local(await pc.createOffer()),
        publish: async () => {
            stream = await navigator.mediaDevices.getUserMedia({
                audio: {echoCancellation: true, noiseSuppression: true, autoGainControl: true}
            });
            const track = stream.getAudioTracks()[0];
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
            const tracks = stream ? stream.getTracks() : [];
            tracks.forEach(track => track.stop());
            for (const player of players) {
                player.pause();
                player.srcObject = null;
                player.remove();
            }
            pc.close();
            window.__rtcdDone = tracks.every(track => track.readyState === "ended")
                && pc.signalingState === "closed";
            return window.__rtcdDone;
        }
    };
})();
