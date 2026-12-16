"""Single network namespace for the loopback-only native services."""
import base64
import json
import os
from pathlib import Path
import signal
import ssl
import subprocess
import sys
import time
from urllib.request import Request, urlopen
from uuid import UUID

root = Path(os.environ.get("STRATADB_DATA", "/data"))
secrets = Path(os.environ.get("STRATADB_SECRETS", "/run/stratadb"))
cluster = os.environ.get("STRATADB_CLUSTER_ID")
gateway = Path(__file__).resolve().parent / "studio/server.py"
if not gateway.exists():
    gateway = gateway.parent.parent.parent / "studio/server.py"


def health():
    context = ssl.create_default_context(cafile=str(secrets / "cert.pem"))
    auth = base64.b64encode((secrets / "credentials").read_bytes().rstrip(b"\r\n")).decode()
    def get(path):
        req = Request("https://127.0.0.1:7410/api/" + path, headers={"Authorization": "Basic " + auth})
        with urlopen(req, context=context, timeout=4) as response:
            return json.load(response)
    if "requests" not in get("telemetry"):
        raise RuntimeError("SQL service unavailable")
    if cluster:
        nodes = get("cluster")["nodes"]
        if len(nodes) != 3 or not all(node.get("status") for node in nodes):
            raise RuntimeError("Replica unavailable")
        if sum(node["status"]["role"] == "leader" for node in nodes) != 1:
            raise RuntimeError("Waiting for cluster election")


def run():
    children = []
    def launch(command):
        child = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        children.append(child)
        ready = child.stdout.readline().strip()
        if not ready.startswith(("READY ", "https://")):
            raise RuntimeError(f"Startup failed for {command[0]}")
        print(ready)

    def shutdown(*_):
        raise SystemExit(0)

    signal.signal(signal.SIGTERM, shutdown)
    try:
        launch(["stratadb_server", str(root / "standalone.sdb"), "7432", "8"])
        command = [sys.executable, str(gateway), "--tls-cert", str(secrets / "cert.pem"),
                   "--tls-key", str(secrets / "key.pem"), "--credentials", str(secrets / "credentials")]
        if os.environ.get("STRATADB_CONTAINER") == "1":
            command.append("--container")
        if cluster:
            if not UUID(cluster).int or str(UUID(cluster)) != cluster:
                raise ValueError("Expected a canonical nonzero cluster UUID")
            for node in (1, 2, 3):
                directory = root / f"member-{node}"
                directory.mkdir(exist_ok=True)
                port = str(18430 + node)
                launch(["stratadb_replica", str(node), str(directory), "17431", "17432", "17433",
                        port, "--cluster-id", cluster])
                command.extend(["--replica-port", port])
        launch(command)
        while all(child.poll() is None for child in children):
            time.sleep(0.25)
        raise RuntimeError("A StrataDB service stopped")
    finally:
        for child in reversed(children):
            if child.args[0] == "stratadb_replica":
                child.stdin.close()
            elif child.poll() is None:
                child.terminate()
            try:
                child.wait(timeout=2)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()


if __name__ == "__main__":
    if sys.argv[1:] == ["health"]:
        health()
    else:
        run()
