# SPDX-License-Identifier: MIT
import json
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


def fixture(path, tall, unread):
    team, channel, root, reply = (letter * 26 for letter in "tcrp")
    user = "synthetic-user"
    now = 1700000000000
    if path.endswith("/users/me/teams"):
        return [{"id": team, "name": "lab", "display_name": "DemoTeam", "type": "O"}]
    if path.endswith("/channels"):
        return [{"id": channel, "team_id": team, "name": "fixturetown", "type": "O",
                 "display_name": "FixtureTown", "last_post_at": now, "total_msg_count": 2,
                 "total_msg_count_root": 1}]
    if unread and path.endswith("/channel_members"):
        return [{"channel_id": channel, "user_id": user, "msg_count": 1,
                 "msg_count_root": 0, "mention_count": 1, "last_viewed_at": now - 100}]
    if path.endswith("/channel_members"):
        return [{"channel_id": channel, "user_id": user, "msg_count": 2,
                 "msg_count_root": 1, "last_viewed_at": now + 1}]
    if path.endswith("/channels/categories"):
        return {"order": ["regular"], "categories": [{"id": "regular", "team_id": team,
                "display_name": "Channels", "type": "channels", "channel_ids": [channel]}]}
    post = {"id": root, "channel_id": channel, "user_id": user, "create_at": now, "update_at": now,
            "reply_count": 1, "message": "RootBeacon\n" + "wide 界 " * 15 + "\x1b]52;c;test\x07"}
    if unread:
        post["user_id"] = "fixture-peer"
    if tall:
        post["message"] = "\n".join(["TopBeacon"] + [{19: "WheelBeacon", 170: "PageBeacon"}.get(i, f"Line {i}") for i in range(198)] + ["TailBeacon"])
    if path.endswith("/posts/" + root):
        return post
    if path.endswith("/posts") and tall == "neighbors":
        before = dict(post, id="b" * 26, message="BeforeBeacon", create_at=now-1, reply_count=0)
        after = dict(post, id="a" * 26, message="AfterBeacon", create_at=now+1, reply_count=0)
        return {"order": [after["id"], root, before["id"]],
                "posts": {before["id"]: before, root: post, after["id"]: after}}
    if path.endswith("/posts"):
        return {"order": [root], "posts": {root: post}}
    if path.endswith("/thread"):
        child = dict(post, id=reply, root_id=root, create_at=now + 1, update_at=now + 1,
                     reply_count=1, message="ThreadBeacon")
        return {"order": [reply, root], "posts": {root: post, reply: child}, "total_replies": 1}
    return []


class Identity(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def unauthorized(self):
        self.send_response(401)
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(b'{"message":"fixture unauthorized","status_code":401}')

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        content = self.rfile.read(length)
        if self.path.endswith("/pin"):
            if self.server.deny_pin:
                return self.unauthorized()
            self.send_response(403)
            self.send_header("Content-Type", "application/json")
            self.end_headers()
            self.wfile.write(b'{"message":"fixture denial"}')
            return
        if "/channels/members/" in self.path or self.path.endswith("/view"):
            self.server.view_requests.append((self.path, json.loads(content)))
            self.server.read_mark.set()
        if self.path == "/api/v4/users/ids" and "fixture-peer" in json.loads(content):
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.end_headers()
            self.wfile.write(b'[{"id":"fixture-peer","username":"AuthorBeacon","first_name":"AuthorBeacon"}]')
        elif self.path == "/api/v4/files":
            self.server.uploaded = b"fixture-bytes" in content and b"c" * 26 in content
            self.send_response(201)
            self.send_header("Content-Type", "application/json")
            self.end_headers()
            self.wfile.write(json.dumps({"file_infos": [{"id": "f" * 26}]}).encode())
        elif self.path == "/api/v4/drafts":
            if self.server.local_only:
                return self.send_error(501)
            draft = dict(json.loads(content), update_at=int(time.time() * 1000), user_id="synthetic-user")
            self.server.drafts[draft["root_id"]] = draft
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.end_headers()
            self.wfile.write(json.dumps(draft).encode())
        elif self.path == "/api/v4/posts":
            post = json.loads(content)
            self.server.attempts.append(post)
            if self.server.reject_next_post:
                self.server.reject_next_post = False
                self.send_response(503)
                self.send_header("Content-Type", "application/json")
                self.end_headers()
                self.wfile.write(b'{"message":"temporary outage"}')
                return
            self.server.sent.append(post)
            n = len(self.server.sent)
            result = dict(post, id=str(n) * 26, user_id="synthetic-user",
                          create_at=1700000000000 + n + 2, update_at=1700000000000 + n + 2)
            self.send_response(201)
            self.send_header("Content-Type", "application/json")
            self.end_headers()
            self.wfile.write(json.dumps(result).encode())
            self.server.created.set()
        elif self.path == "/api/v4/users/login":
            data = json.loads(content)
            self.server.exact_credentials = (data.get("login_id") == "SeCond"
                                             and data.get("password") == "private-test-valueJK!Я")
            self.send_response(200)
            self.send_header("Token", "second-session")
            self.end_headers()
            self.wfile.write(b'{"id":"second-user","username":"second"}')
        else:
            self.send_response(200)
            self.end_headers()
            self.wfile.write(b"[]")

    def do_GET(self):
        self.server.routes.add(self.path.split("?")[0])
        path = self.path.split("?")[0]
        rows = fixture(path, self.server.tall, self.server.unread) if self.server.browse else []
        if self.server.sidebar:
            ids = [f"{i:026d}" for i in range(60)]
            if path.endswith("/channels"):
                rows = [dict(rows[0], id=key, name=f"room{i:02d}", display_name=f"Room{i:02d}")
                        for i, key in enumerate(ids)]
            elif path.endswith("/channel_members"):
                rows = [dict(rows[0], channel_id=key) for key in ids]
            elif path.endswith("/channels/categories"):
                rows["categories"][0]["channel_ids"] = ids
        if path.endswith("/drafts"):
            if self.server.local_only:
                return self.send_error(501)
            rows = list(self.server.drafts.values())
        body = json.dumps(rows).encode()
        if self.path == "/api/v4/users/me":
            self.server.identity.set()
            if self.server.expired:
                return self.unauthorized()
            self.server.release.wait(8)
            body = b'{"id":"synthetic-user","username":"synthetic"}'
        elif "/config/client" in self.path:
            body = json.dumps(self.server.client_config).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass


def start_server(mode, port=0):
    server = ThreadingHTTPServer(("127.0.0.1", port), Identity)
    server.client_config = {}
    server.local_only = mode == "restart"
    server.deny_pin = server.expired = False
    server.routes = set()
    server.unread = isinstance(mode, str) and mode.endswith("read")
    server.view_requests = []
    server.tall = mode if mode in ("tall", "long_read", "neighbors") else None
    server.drafts = {}
    server.sidebar = mode == "sidebar"
    server.browse = mode in ("local_session", "browse", "sidebar", "tall", "send", "restart", "expired", "outage", "reconnect", "read", "open_read", "split_read", "long_read", "neighbors", "files")
    server.sent = []
    server.attempts = []
    server.reject_next_post = False
    server.created = threading.Event()
    server.read_mark = threading.Event()
    server.identity = threading.Event()
    server.release = threading.Event()
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server
