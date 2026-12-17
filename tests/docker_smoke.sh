#!/usr/bin/env bash
# Unique projects prevent reuse of an existing deployment.
set -euo pipefail
umask 077
export STRATADB_SECRETS=$(mktemp -d)
trap 'rm -f "$STRATADB_SECRETS"/{cert.pem,key.pem,credentials}; rmdir "$STRATADB_SECRETS"' EXIT
openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj /CN=127.0.0.1 \
    -addext subjectAltName=IP:127.0.0.1 -keyout "$STRATADB_SECRETS/key.pem" \
    -out "$STRATADB_SECRETS/cert.pem" 2>/dev/null
printf 'studio:%s\n' "$(openssl rand -hex 24)" > "$STRATADB_SECRETS/credentials"
case "$(uname -s)" in
    Linux)
        setfacl -m u:10001:rx "$STRATADB_SECRETS"
        setfacl -m u:10001:r "$STRATADB_SECRETS"/*
        ;;
    Darwin)
        # Docker Desktop mediates file sharing. Test the real mount, never broaden host permissions.
        ;;
    *) echo "Requires Linux or Docker Desktop on macOS" >&2; exit 1 ;;
esac
active=""
cleanup() {
    if [[ -n "$active" ]]; then docker compose down || echo "Inspect $active" >&2; fi
    rm -f "$STRATADB_SECRETS"/{cert.pem,key.pem,credentials}
    rmdir "$STRATADB_SECRETS"
}
trap cleanup EXIT
for mode in single cluster; do
    export COMPOSE_PROJECT_NAME="strata-check-$(openssl rand -hex 12)"
    export STRATADB_CLUSTER_ID=""
    if [[ "$mode" == cluster ]]; then
        STRATADB_CLUSTER_ID=$(python3 -c 'import uuid; print(uuid.uuid4())')
    fi
    docker compose config -q
    active="$COMPOSE_PROJECT_NAME"
    docker compose build
    docker compose run --rm -T --no-deps database sh -ec 'test "$(id -u)" = 10001 && test -x /run/stratadb
        for f in credentials key.pem cert.pem; do test -r "/run/stratadb/$f"; done'
    docker compose up -d --wait --wait-timeout 150
    docker inspect --format '{{json .NetworkSettings.Ports}}' "$(docker compose ps -q database)" |
        python3 -c 'import sys,json; assert json.load(sys.stdin) == {"7410/tcp":[{"HostIp":"127.0.0.1","HostPort":"7410"}]}'
    for action in seed check; do
        if [[ "$action" == check ]]; then
            docker compose restart
            docker compose up -d --wait --wait-timeout 120
        fi
        docker compose exec -T database python3 local.py health
        docker compose exec -T database python3 - "$action" "$mode" < tests/deployment_probe.py
        python3 - <<'PY'
import base64, json, os, ssl, urllib.request
from pathlib import Path
p = Path(os.environ["STRATADB_SECRETS"])
tls = ssl.create_default_context(cafile=str(p / "cert.pem"))
auth = base64.b64encode((p / "credentials").read_bytes().strip()).decode()
req = urllib.request.Request("https://127.0.0.1:7410/api/query", b'{"sql":"SELECT id FROM durable"}',
                             {"Authorization": "Basic " + auth, "Content-Type": "application/json"})
with urllib.request.urlopen(req, timeout=5, context=tls) as response:
    assert json.load(response)["rows"] == [[42]]
PY
    done
    docker compose stop
    test "$(docker inspect --format '{{.State.ExitCode}}' "$(docker compose ps -aq database)")" = 0
    docker compose down
    active=""
done
