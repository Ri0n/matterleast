#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Only for a disposable Debian CI container. Never use a real login or host key.
set -euo pipefail
[[ $EUID == 0 && -f /.dockerenv && $GITHUB_ACTIONS == true ]]
root=$(mktemp -d)
chmod 755 "$root"
home=$root/home
mkdir -m700 "$home"
user=terminal-test
useradd -M -d "$home" -s /bin/sh -p '*' "$user"
trap 'if [[ -n $daemon ]]; then kill "$daemon" 2>/dev/null || true; fi; runuser -u "$user" -- tmux -S "$home/mux" kill-server 2>/dev/null || true; userdel "$user" || true; rm -rf -- "$root"' EXIT
daemon=
install -d -m755 /run/sshd
chown "$user" "$home"
ssh-keygen -q -t ed25519 -N '' -f "$root/host"
runuser -u "$user" -- ssh-keygen -q -t ed25519 -N '' -f "$home/key"
echo "[127.0.0.1]:2222 $(cat "$root/host.pub")" >"$home/known"
cat >"$root/config" <<EOF
ListenAddress 127.0.0.1:2222
HostKey $root/host
PidFile $root/pid
AllowUsers $user
AuthorizedKeysFile $home/key.pub
AuthenticationMethods publickey
PasswordAuthentication no
KbdInteractiveAuthentication no
DisableForwarding yes
PermitUserRC no
PrintMotd no
PrintLastLog no
ForceCommand LC_ALL=C.UTF-8 exec /usr/bin/tmux -f /dev/null -S $home/mux new-session -A -s check '/usr/bin/matterleast-tui --language en'
EOF
/usr/sbin/sshd -D -e -f "$root/config" &
daemon=$!
for i in {1..50}; do
    [[ -s $root/pid ]] && break
    kill -0 "$daemon"
    sleep .1
done
test -s "$root/pid"
install -m644 tests/terminal/{fixture_server,ssh_test}.py "$home/"
runuser -u "$user" -- env -i HOME="$home" PATH=/usr/bin:/bin LC_ALL=C.UTF-8 TERM=xterm-256color \
    timeout 75 python3 "$home/ssh_test.py"
