"""Verify Studio HTTP responses originate from the native database."""

import faulthandler
import json
import select
import subprocess
import sys
import tempfile
from contextlib import contextmanager
from http.client import HTTPConnection
from pathlib import Path
from urllib.parse import urlsplit

repo = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(repo))
from network_integration import server
from stratadb import connect


@contextmanager
def studio_gateway(sql_port):
    command = [sys.executable, "-X", "faulthandler", str(repo / "studio/server.py"),
               "--port", "0", "--sql-port", str(sql_port)]
    with tempfile.TemporaryFile(mode="w+t") as diagnostics, subprocess.Popen(
        command, stdout=subprocess.PIPE, stderr=diagnostics, text=True,
    ) as gateway:
        try:
            if not select.select([gateway.stdout], [], [], 5)[0]:
                raise AssertionError("Studio gateway did not announce its endpoint")
            origin = urlsplit(gateway.stdout.readline().strip())
            assert origin.scheme == "http" and origin.hostname == "127.0.0.1" and origin.port, origin
            yield origin.port
            assert gateway.poll() is None, "Studio gateway exited during the test"
        except BaseException:
            diagnostics.seek(0)
            if output := diagnostics.read():
                print(output, file=sys.stderr, end="", flush=True)
            raise
        finally:
            if gateway.poll() is None:
                gateway.terminate()
            try:
                gateway.wait(timeout=3)
            except subprocess.TimeoutExpired:
                gateway.kill()
                gateway.wait(timeout=3)
                raise


def main(executable):
    with tempfile.TemporaryDirectory(prefix="stratadb-studio-test-") as directory:
        with server(executable, Path(directory) / "demo.sdb") as port:
            with connect(port=port) as db:
                db.execute("CREATE TABLE items (id BIGINT PRIMARY KEY, value VARCHAR(50))")
                db.execute("INSERT INTO items VALUES (?, ?)", (2**63 - 1, "native storage"))
            with studio_gateway(port) as studio_port:
                check(studio_port)


def check(port):
    def request(path, body=None, headers=None):
        headers = dict(headers or {})
        payload = None if body is None else json.dumps(body).encode()
        if payload is not None:
            headers["Content-Type"] = "application/json"
        # Talk directly to the test's loopback server, independent of system proxies.
        connection = HTTPConnection("127.0.0.1", port, timeout=6)
        try:
            connection.request("POST" if payload is not None else "GET", path, payload, headers)
            with connection.getresponse() as response:
                data = response.read()
                return response.status, (json.loads(data) if response.headers.get_content_type() ==
                                         "application/json" else data)
        except OSError as error:
            raise AssertionError(f"Studio request failed for {path}: {error}") from error
        finally:
            connection.close()

    assert b"StrataDB Studio" in request("/")[1]
    assert request("/", headers={"Sec-Fetch-Site": "cross-site"})[0] == 200
    assert request("/api/catalog", headers={"Sec-Fetch-Site": "cross-site"})[0] == 403
    assert request("/studio.js")[0] == 200
    assert request("/api/catalog")[1]["tables"] == ["items"]
    schema = request("/api/catalog?table=items")[1]
    assert schema["schema"]["rows"][0][:2] == ["id", "BIGINT"]
    assert schema["indexes"]["rows"][0][1] == "id"
    assert request("/api/telemetry")[0] == 200
    assert request("/api/query", {"sql": "SELECT * FROM items"})[1]["rows"] == [
        [str(2**63 - 1), "native storage"]
    ]
    statement = "SELECT value FROM items WHERE id = 9223372036854775807"
    plan = request("/api/query", {"sql": statement, "mode": "analyze"})[1]["plan"]
    assert plan["access"] == "index_lookup" and plan["actual"] is not None
    assert request("/api/query", {"sql": "DELETE FROM items"})[0] == 400
    assert request("/api/query", {"sql": "SELECT * FROM items; DROP TABLE items"})[0] == 400
    assert request("/api/query", {"sql": statement}, {"Origin": "http://other.invalid"})[0] == 403
    assert request("/api/cluster")[1] == {"nodes": []}
    assert request("/api/catalog")[1]["tables"] == ["items"]
    print("Verified live catalog, typed rows, EXPLAIN ANALYZE, telemetry and Studio request boundaries")


if __name__ == "__main__":
    faulthandler.dump_traceback_later(20)
    try:
        main(sys.argv[1])
    finally:
        faulthandler.cancel_dump_traceback_later()
