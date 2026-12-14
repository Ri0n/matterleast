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

function callsScreenFrame(request, sequence, jpeg) {
    const consumed = () => CallsNative.screenFrameConsumed(request, sequence);
    if (callsClosed || !callsPeer) { consumed(); return; }
    callsPeer.screenFrame(request, sequence, jpeg, consumed);
}

function callsCommand(encoded) {
    const command = JSON.parse(encoded);
    // A visibility loss must invalidate pending camera capture immediately,
    // even when a permission/capture promise is still waiting.
    if (command.type === "cameraAllowed" && callsPeer && !command.value) {
        void callsPeer.setCameraAllowed(false);
        return;
    }
    // Revoke publication synchronously with the command, not after an
    // unrelated camera/SDP promise finishes. Pending JPEG decodes are fenced.
    if (command.type === "screenStop" && callsPeer) {
        // Revoke now and again in the serialized queue: prepare may have
        // been queued but not executed when this stop was delivered.
        callsPeer.stopScreen(command.value.request);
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
            case "screenPrepare":
                description = await callsPeer.prepareScreen(command.value.request);
                break;
            case "screenPublishing":
                await callsPeer.publishScreen(command.value.request, command.value.enabled);
                break;
            case "screenStop":
                callsPeer.stopScreen(command.value.request);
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
