"""Run the deployment supervisor with disposable native databases and TLS material."""
import os
import base64
import json
from pathlib import Path
import secrets
import ssl
import subprocess
import sys
import tempfile
import time
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen
import uuid

with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1",
                    "-keyout", str(root / "key.pem"), "-out", str(root / "cert.pem")],
                   stderr=subprocess.DEVNULL, check=True)
    credentials = root / "credentials"
    for invalid in (None, "studio:short"):
        if invalid:
            credentials.write_text(invalid)
        rejected = subprocess.run([sys.executable, "studio/server.py", "--container", "--port", "0",
                                   "--credentials", str(credentials), "--tls-cert", str(root / "cert.pem"),
                                   "--tls-key", str(root / "key.pem")], capture_output=True, timeout=5)
        assert rejected.returncode != 0 and not rejected.stdout
    credentials.write_text("studio:" + secrets.token_hex(24))
    credentials.chmod(0o600)
    auth = "Basic " + base64.b64encode(credentials.read_bytes()).decode()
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
            subprocess.run([sys.executable, "tests/deployment_probe.py", "check" if attempt else "seed",
                            "cluster"], check=True, timeout=30)
            try:
                urlopen("https://127.0.0.1:7410/api/telemetry", timeout=4)
            except URLError as error:
                assert isinstance(error.reason, ssl.SSLCertVerificationError)
            else:
                raise AssertionError("Untrusted certificate accepted")
            req = Request("https://127.0.0.1:7410/api/query", b'{"sql":"SELECT * FROM durable"}',
                          {"Content-Type": "application/json", "Authorization": auth})
            with urlopen(req, context=context, timeout=5) as response:
                assert json.load(response)["rows"] == [[42]]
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
