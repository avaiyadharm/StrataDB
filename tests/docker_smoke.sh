#!/usr/bin/env bash
# Linux CI only. Unique projects prevent reuse of an existing deployment.
set -euo pipefail
umask 077
export STRATADB_SECRETS=$(mktemp -d)
trap 'rm -f "$STRATADB_SECRETS"/{cert.pem,key.pem,credentials}; rmdir "$STRATADB_SECRETS"' EXIT
openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj /CN=127.0.0.1 \
    -addext subjectAltName=IP:127.0.0.1 -keyout "$STRATADB_SECRETS/key.pem" \
    -out "$STRATADB_SECRETS/cert.pem" 2>/dev/null
printf 'studio:%s\n' "$(openssl rand -hex 24)" > "$STRATADB_SECRETS/credentials"
setfacl -m u:10001:rx "$STRATADB_SECRETS"
setfacl -m u:10001:r "$STRATADB_SECRETS"/*
for mode in single cluster; do
    export COMPOSE_PROJECT_NAME="strata-check-$(openssl rand -hex 12)"
    export STRATADB_CLUSTER_ID=""
    if [[ "$mode" == cluster ]]; then
        STRATADB_CLUSTER_ID=$(python3 -c 'import uuid; print(uuid.uuid4())')
    fi
    docker compose config -q
    docker compose up --build -d --wait --wait-timeout 150
    docker compose exec -T database sh -ec 'test "$(id -u)" = 10001 && test -x /run/stratadb
        for f in credentials key.pem cert.pem; do test -r "/run/stratadb/$f"; done'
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
done
