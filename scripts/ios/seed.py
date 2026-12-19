# SPDX-License-Identifier: MIT
"""Create a fresh local workspace. Only the UI logs in after setup."""
import json
import os
import secrets
import urllib.request
from pathlib import Path


def post(path, data, token=None):
    headers = {"Content-Type": "application/json"}
    if token:
        headers["Authorization"] = "Bearer " + token
    request = urllib.request.Request("http://127.0.0.1:18065/api/v4/" + path,
                                     data=json.dumps(data).encode(), headers=headers)
    with urllib.request.urlopen(request, timeout=15) as response:
        return json.load(response), response.headers.get("Token")


password = secrets.token_hex(18) + "Aa1!"
login = "user-a"
post("users", {"email": "a@example.com", "username": login, "password": password})
_, token = post("users/login", {"login_id": login, "password": password})
if not token:
    raise RuntimeError("Fixture login returned no session")
team, _ = post("teams", {"name": "team-a", "display_name": "Team A", "type": "O"}, token)
channel, _ = post("channels", {"team_id": team["id"], "name": "channel-a",
                                "display_name": "Channel A", "type": "O"}, token)
message = "Integration message " + secrets.token_hex(4)
post("posts", {"channel_id": channel["id"], "message": message}, token)
post("users/logout", {}, token)
os.umask(0o077)
Path("fixture.json").write_text(json.dumps({"login": login, "password": password,
                                          "channel": channel["id"], "message": message}))
print("Created a local team, channel and post. Setup session closed.")
