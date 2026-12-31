import {test} from "node:test";
import assert from "node:assert/strict";
import worker from "./worker.mjs";

const origin = "https://repo.example.invalid";
const path = "/fdroid/repo/matterleast-9.8-android-arm64.apk";
const target = "https://github.com/Ri0n/matterleast/releases/download/v9.8/matterleast-9.8-android-arm64.apk";

test("stable APK paths are streamed from the matching release and redirects are followed", async (t) => {
    const body = new ReadableStream({start(controller) { controller.enqueue(new Uint8Array([1, 2])); controller.close(); }});
    const upstream = new Response(body, {status: 200});
    const fetch = t.mock.method(globalThis, "fetch", async (url, options) => {
        assert.equal(url, target);
        assert.equal(options.method, "GET");
        assert.equal(options.redirect, "follow");
        assert.equal(options.headers.has("Authorization"), false);
        assert.equal(options.headers.has("Cookie"), false);
        return upstream;
    });
    const result = await worker.fetch(new Request(origin + path + "?ignored=1", {
        headers: {Authorization: "Bearer synthetic", Cookie: "session=synthetic"}
    }));
    assert.equal(result, upstream);
    assert.equal(fetch.mock.callCount(), 1);
});

test("HEAD and resumed GET preserve upstream status and range headers", async (t) => {
    t.mock.method(globalThis, "fetch", async (url, options) => {
        assert.equal(url, target);
        assert.equal(options.headers.get("Range"), "bytes=2-3");
        assert.equal(options.headers.get("If-Range"), '"synthetic"');
        return new Response(options.method === "HEAD" ? null : new Uint8Array([3, 4]), {
            status: 206, headers: {"Content-Range": "bytes 2-3/4"}
        });
    });
    for (const method of ["HEAD", "GET"]) {
        const result = await worker.fetch(new Request(origin + path, {
            method, headers: {Range: "bytes=2-3", "If-Range": '"synthetic"'}
        }));
        assert.equal(result.status, 206);
        assert.equal(result.headers.get("Content-Range"), "bytes 2-3/4");
        if (method === "GET")
            assert.deepEqual(new Uint8Array(await result.arrayBuffer()), new Uint8Array([3, 4]));
    }
});

test("no open proxy or nightly downloads", async (t) => {
    const fetch = t.mock.method(globalThis, "fetch", async () => { throw new Error("unexpected fetch"); });
    for (const invalid of ["/fdroid/repo/index-v2.json", "/fdroid/repo/matterleast-9.8.7-android-arm64.apk",
                            path + "/other", "/https://example.invalid/asset.apk"]) {
        assert.equal((await worker.fetch(new Request(origin + invalid))).status, 404);
    }
    assert.equal((await worker.fetch(new Request(origin + path, {method: "POST"}))).status, 405);
    assert.equal(fetch.mock.callCount(), 0);
});
