// The index is hosted by Static Assets. Only versioned stable APK paths
// reach this handler, including paths from a client's older cached index.
export default {
    async fetch(request) {
        if (request.method !== "GET" && request.method !== "HEAD")
            return new Response(null, {status: 405, headers: {Allow: "GET, HEAD"}});

        const url = new URL(request.url);
        if (url.pathname === "/")
            return Response.redirect(new URL("/fdroid/repo/", url), 302);

        const apk = /^\/fdroid\/repo\/(matterleast-([0-9]+\.[0-9]+)-android-arm64\.apk)$/.exec(url.pathname);
        if (!apk)
            return new Response(null, {status: 404});

        const headers = new Headers();
        for (const name of ["Range", "If-Range"]) {
            if (request.headers.has(name))
                headers.set(name, request.headers.get(name));
        }

        // Follow GitHub's asset redirect at the edge. Do not pass user
        // credentials or buffer the APK. Preserve upstream status and ranges.
        return fetch(`https://github.com/Ri0n/matterleast/releases/download/v${apk[2]}/${apk[1]}`, {
            method: request.method,
            headers,
            redirect: "follow",
        });
    }
};
