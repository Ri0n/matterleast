#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# This script owns the local services for the duration of its child process.
set -euo pipefail
repo=$PWD
cd "$RUNNER_TEMP/ios-server"
mkdir -p pg config data
tar -xJf postgres.txz -C pg
chmod +x mattermost pg/bin/*
export LC_ALL=C
pg/bin/initdb -D db -U fixture -A trust -E UTF8 >/dev/null
pg/bin/pg_ctl -D db -l "$PWD/postgres.log" -o "-h 127.0.0.1 -p 15432 -k /tmp" -w start
cleanup() {
    if [[ -n "${server_pid:-}" ]]; then kill "$server_pid" || true; fi
    pg/bin/pg_ctl -D db -m fast -w stop
    rm -f fixture.json
}
trap cleanup EXIT
echo '{}' > config/config.json
export MM_SQLSETTINGS_DRIVERNAME=postgres
export MM_SQLSETTINGS_DATASOURCE='postgres://fixture@127.0.0.1:15432/postgres?sslmode=disable'
export MM_SERVICESETTINGS_LISTENADDRESS=127.0.0.1:18065
export MM_SERVICESETTINGS_SITEURL=http://127.0.0.1:18065
export MM_TEAMSETTINGS_ENABLEOPENSERVER=true
export MM_PLUGINSETTINGS_ENABLE=false
export MM_LOGSETTINGS_ENABLEDIAGNOSTICS=false
export MM_EMAILSETTINGS_SENDEMAILNOTIFICATIONS=false
export MM_EMAILSETTINGS_REQUIREEMAILVERIFICATION=false
./mattermost server >server.log 2>&1 &
server_pid=$!
for i in {1..120}; do
    if curl -fsS http://127.0.0.1:18065/api/v4/system/ping >/dev/null 2>&1; then
        python3 "$repo/scripts/ios/seed.py"
        (cd "$repo" && "$@")
        exit 0
    fi
    kill -0 "$server_pid" 2>/dev/null || break
    sleep 1
done
tail -40 server.log
exit 1
