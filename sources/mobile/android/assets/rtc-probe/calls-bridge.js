// SPDX-License-Identifier: MIT
"use strict";

// Only the bundled call page exposes the native event endpoint. Commands
// run serially, so remote SDP and ICE cannot overlap a pending operation.
let callsPeer = null;
let callsQueue = Promise.resolve();
let callsClosed = false;
let callsBusy = false;
let pendingCandidates = [];

function callsEvent(type, value) {
    if (!callsClosed)
        CallsNative.post(JSON.stringify({type, value}));
}

function callsNotify(type, value) {
    if (type === "candidate" && callsBusy)
        pendingCandidates.push(value);
    else
        callsEvent(type, value);
}

function callsShutdown() {
    callsClosed = true;
    pendingCandidates = [];
    if (callsPeer) callsPeer.close();
    callsPeer = null;
}

function callsCommand(encoded) {
    const command = JSON.parse(encoded);
    // A visibility loss must invalidate pending camera capture immediately,
    // even when a permission/capture promise is still waiting.
    if (command.type === "cameraAllowed" && callsPeer && !command.value) {
        void callsPeer.setCameraAllowed(false);
        return;
    }
    callsQueue = callsQueue.then(async () => {
        if (callsClosed) return;
        callsBusy = true;
        try {
            let description = null;
            switch (command.type) {
            case "start":
                if (callsPeer) throw new Error("Media already started");
                callsPeer = createCallsPeer(command.value.iceServers, false, callsNotify, command.value.video);
                callsPeer.setVideoFrames(command.value.videoFrames !== false);
                description = await callsPeer.start();
                break;
            case "description":
                description = await callsPeer.description(command.value);
                break;
            case "candidate":
                await callsPeer.ice(command.value);
                break;
            case "mute":
                callsPeer.setMuted(command.value);
                break;
            case "cameraAllowed":
                await callsPeer.setCameraAllowed(command.value);
                break;
            case "camera":
                await callsPeer.setCamera(command.value);
                break;
            case "cameraPublishing":
                await callsPeer.publishCamera(command.value);
                break;
            case "switchCamera":
                await callsPeer.switchCamera();
                break;
            case "videoFrames":
                callsPeer.setVideoFrames(command.value);
                break;
            default:
                throw new Error("Unknown media command");
            }
            if (description) callsEvent("description", description);
            for (const candidate of pendingCandidates)
                callsEvent("candidate", candidate);
            pendingCandidates = [];
        } catch (error) {
            callsEvent("error", String(error));
            callsShutdown();
        } finally {
            callsBusy = false;
        }
    });
}
window.addEventListener("pagehide", callsShutdown);
