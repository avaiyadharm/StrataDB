"""Run the deployment supervisor with disposable native databases and TLS material."""
import os
from pathlib import Path
import secrets
import ssl
import subprocess
import sys
import tempfile
import time
from urllib.error import HTTPError
from urllib.request import Request, urlopen
import uuid

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "sdk/python/src"))
from stratadb import connect, connect_cluster

with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1",
                    "-keyout", str(root / "key.pem"), "-out", str(root / "cert.pem")],
                   stderr=subprocess.DEVNULL, check=True)
    (root / "credentials").write_text("studio:" + secrets.token_hex(24))
    env = dict(os.environ, STRATADB_DATA=directory, STRATADB_SECRETS=directory,
               STRATADB_CONTAINER="0", STRATADB_CLUSTER_ID=str(uuid.uuid4()),
               PATH=str(Path(sys.argv[1]).resolve()) + os.pathsep + os.environ["PATH"])
    command = [sys.executable, "deploy/local.py"]
    context = ssl.create_default_context(cafile=str(root / "cert.pem"))
    for attempt in range(2):
        process = subprocess.Popen(command, env=env)
        try:
            deadline = time.monotonic() + 30
            while True:
                assert process.poll() is None
                probe = subprocess.run(command + ["health"], env=env, capture_output=True, timeout=10)
                if probe.returncode == 0:
                    break
                assert time.monotonic() < deadline, probe.stderr
                time.sleep(0.3)
            assert process.poll() is None
            endpoints = [("127.0.0.1", port) for port in (18431, 18432, 18433)]
            with connect_cluster(endpoints) as cluster:
                for endpoint in endpoints:
                    position = cluster.snapshots(endpoint)
                    assert position["index"] == 0 and len(position["sending"]) == 3
            with connect(port=7432) as db:
                if not attempt:
                    db.execute("CREATE TABLE durable (id BIGINT PRIMARY KEY)")
                    db.execute("INSERT INTO durable VALUES (42)")
                assert db.query("SELECT id FROM durable") == [(42,)]
            for headers in ({}, {"Authorization": "Basic invalid"}):
                try:
                    urlopen(Request("https://127.0.0.1:7410/api/telemetry", headers=headers),
                            context=context, timeout=4)
                except HTTPError as error:
                    assert error.code == 401
                    error.close()
                else:
                    raise AssertionError("Unauthorized access")
        finally:
            process.terminate()
            process.wait(timeout=15)
    print("TLS, credential rejection, native SQL health and three-member election passed across restart")
