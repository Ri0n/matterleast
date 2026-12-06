#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise a real Mattermost DM invitation on an installed Android client."""
import argparse
from contextlib import ExitStack
import json
from pathlib import Path
import re
import ssl
import subprocess
import time
from urllib.parse import urlsplit, urlunsplit
from urllib.request import Request, urlopen

import websocket

PACKAGE = 'io.github.ri0n.matterleast'
ACTIVITY = PACKAGE + '/.MatterLeastActivity'
CALLS = '/plugins/com.mattermost.calls'
EVENT = 'custom_com.mattermost.calls_'


def until(description, predicate, seconds=10):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        result = predicate()
        if result:
            return result
        time.sleep(0.2)
    raise RuntimeError('Timed out waiting for ' + description)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--url', required=True, help='Lab Mattermost URL reachable from this host')
    parser.add_argument('--credentials', required=True, type=Path, help='Lab JSON with alice and bob passwords')
    parser.add_argument('--ca', help='Lab CA certificate for a private HTTPS endpoint')
    parser.add_argument('--adb', default='adb')
    parser.add_argument('--serial', help='ADB serial if multiple devices are connected')
    parser.add_argument('--screen-off', action='store_true', help='Turn the display off before the invitation')
    parser.add_argument('--resume', action='store_true', help='Return to the app during the same live invitation')
    args = parser.parse_args()
    if args.screen_off and args.resume:
        parser.error('Resume requires an unlocked screen. Run the scenarios separately.')

    def adb(*command):
        selector = ['-s', args.serial] if args.serial else []
        return subprocess.check_output([args.adb, *selector, *command], text=True, timeout=10).strip()

    def pid():
        try:
            return adb('shell', 'pidof', PACKAGE)
        except subprocess.CalledProcessError as exc:
            if exc.returncode != 1:
                raise
            return ''

    def resumed():
        activities = adb('shell', 'dumpsys', 'activity', 'activities')
        return any(ACTIVITY in line for line in activities.splitlines() if 'ResumedActivity:' in line)

    def active():
        return set(adb('shell', 'cmd', 'notification', 'list').splitlines())

    def screen_awake():
        return 'mWakefulness=Awake' in adb('shell', 'dumpsys', 'power')

    def app_audio_playing():
        player = re.compile(r'AudioPlaybackConfiguration .*u/pid:\d+/' + re.escape(app_pid)
                            + r' state:started\b')
        return player.search(adb('shell', 'dumpsys', 'audio'))

    def system_call_notification():
        if pid() != app_pid:
            raise RuntimeError('MatterLeast process died or restarted during the incoming call')
        records = adb('shell', 'dumpsys', 'notification')
        for key in active() - before:
            if not re.match(r'^\d+\|' + re.escape(PACKAGE) + r'\|1\|', key):
                continue
            if any(key in line and 'channel=incoming_calls' in line for line in records.splitlines()):
                return key
        return ''

    context = ssl.create_default_context(cafile=args.ca)
    base = args.url.rstrip('/')
    credentials = json.loads(args.credentials.read_text())

    def request(path, token=None, data=None, method=None):
        headers = {'Content-Type': 'application/json'}
        if token:
            headers['Authorization'] = 'Bearer ' + token
        encoded = json.dumps(data).encode() if data is not None else None
        with urlopen(Request(base + path, encoded, headers, method=method),
                     context=context, timeout=5) as response:
            body = response.read()
            return (json.loads(body) if body else None), response.headers

    def receive(ws, event, channel=None):
        def matching_event():
            message = json.loads(ws.recv())
            if message.get('event') == event and (
                    channel is None or message.get('broadcast', {}).get('channel_id') == channel
                    or message.get('data', {}).get('channelID') == channel):
                return message.get('data', {}) or True
            return False
        return until(event, matching_event, seconds=5)

    def connect(stack, name):
        user, headers = request('/api/v4/users/login', data={
            'login_id': name, 'password': credentials[name],
        })
        token = headers['Token']
        stack.callback(request, '/api/v4/users/logout', token, method='POST')
        url = urlsplit(base + '/api/v4/websocket')
        ws_url = urlunsplit(('wss' if url.scheme == 'https' else 'ws', url.netloc, url.path, '', ''))
        ws = websocket.create_connection(ws_url, timeout=5, suppress_origin=True,
                                         sslopt={'context': context})
        stack.callback(ws.close)
        ws.send(json.dumps({'seq': 1, 'action': 'authentication_challenge', 'data': {'token': token}}))
        receive(ws, 'hello')
        return user['id'], token, ws

    if not resumed() or not screen_awake() or not (app_pid := pid()):
        raise RuntimeError('Open the installed MatterLeast app as lab Bob on an unlocked device')
    with ExitStack() as stack:
        alice, sender, caller = connect(stack, 'alice')
        bob, receiver, observer = connect(stack, 'bob')
        dm, _ = request('/api/v4/channels/direct', sender, [alice, bob])
        channel = dm['id']

        def call_state():
            return request(CALLS + '/' + channel, receiver)[0].get('call')

        def send(action, seq):
            caller.send(json.dumps({'seq': seq, 'action': EVENT + action,
                                    'data': {'channelID': channel}}))

        if call_state():
            raise RuntimeError('Lab DM already has an active call')

        adb('shell', 'input', 'keyevent', 'KEYCODE_HOME')
        until('app backgrounded', lambda: not resumed())
        if args.screen_off:
            adb('shell', 'input', 'keyevent', 'KEYCODE_SLEEP')
            until('screen off', lambda: not screen_awake())
        before = active()
        send('join', 2)
        try:
            start = receive(observer, EVENT + 'call_start', channel)
            print('PASS: Mattermost delivered call_start to Bob', flush=True)
            key = until('system incoming_calls notification', system_call_notification)
            print('PASS: Android posted the incoming call while the original process was alive', flush=True)

            pattern = re.compile(r'\[' + re.escape(key) + r',\d+,1,')
            until('Android notification sound (check DND, ring volume and channel settings)',
                  lambda: pattern.search(adb('logcat', '-b', 'events', '-d', '-s', 'notification_alert:I')))
            print('PASS: Android reported starting sound for the same notification', flush=True)

            if args.resume:
                adb('shell', 'am', 'start', '-W', '-n', ACTIVITY)
                until('foreground takeover', lambda: resumed() and key not in active())
                state = call_state()
                if pid() != app_pid or not state or state['id'] != start['id']:
                    raise RuntimeError('Foreground takeover did not preserve the live call')
                until('foreground ringtone playback', app_audio_playing)
                print('PASS: foreground ringtone took over during the same live call', flush=True)
        finally:
            send('leave', 3)

        # Leaving as the last participant can update the call post without
        # emitting a call_end WebSocket event.
        until('server call ended', lambda: not call_state())
        until('incoming notification removed', lambda: key not in active())
        if args.resume:
            until('foreground ringtone stopped', lambda: not app_audio_playing())
        if pid() != app_pid:
            raise RuntimeError('Call cleanup did not preserve the app process')
        print('PASS: server hangup cleaned up the invitation', flush=True)


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, OSError, subprocess.SubprocessError, websocket.WebSocketException) as exc:
        # Avoid dumping HTTP or WebSocket response bodies containing account data.
        detail = str(exc) if type(exc) is RuntimeError else type(exc).__name__
        raise SystemExit('FAIL: ' + detail) from None
