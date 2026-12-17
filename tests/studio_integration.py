"""Verify Studio HTTP responses originate from the native database."""

import faulthandler
import json
import os
import re
import selectors
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from http.client import HTTPConnection
from pathlib import Path

repo = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(repo))
from network_integration import server
from stratadb import connect


STARTUP_TIMEOUT = 12
ANNOUNCEMENT_LIMIT = 256


def read_endpoint(gateway, deadline, output):
    with selectors.DefaultSelector() as selector:
        selector.register(gateway.stdout, selectors.EVENT_READ)
        os.set_blocking(gateway.stdout.fileno(), False)
        while b"\n" not in output:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not selector.select(remaining):
                raise AssertionError("Studio gateway did not announce its endpoint before the deadline")
            try:
                chunk = os.read(gateway.stdout.fileno(), ANNOUNCEMENT_LIMIT + 1 - len(output))
            except BlockingIOError:
                continue
            if not chunk:
                raise AssertionError("Studio gateway closed stdout before announcing its endpoint")
            output.extend(chunk)
            if len(output) > ANNOUNCEMENT_LIMIT:
                raise AssertionError("Studio gateway announcement is too long")
    line = output.partition(b"\n")[0]
    match = re.fullmatch(rb"http://127\.0\.0\.1:([1-9][0-9]{0,4})", line)
    if not match or int(match[1]) > 65535:
        raise AssertionError("Invalid Studio gateway endpoint announcement")
    return int(match[1])


def verify_ready(port, deadline):
    remaining = deadline - time.monotonic()
    if remaining <= 0:
        raise AssertionError("No time left to verify Studio HTTP readiness")
    connection = HTTPConnection("127.0.0.1", port, timeout=min(remaining, 3))
    try:
        connection.request("GET", "/api/telemetry")
        with connection.getresponse() as response:
            if response.status != 200:
                raise AssertionError(f"Studio readiness telemetry returned HTTP {response.status}")
            counters = json.loads(response.read(4097))
            if not isinstance(counters, dict) or type(counters.get("connections")) is not int:
                raise AssertionError("Studio readiness telemetry did not return native counters")
    finally:
        connection.close()
    if time.monotonic() > deadline:
        raise AssertionError("Studio HTTP readiness exceeded the deadline")


def stop_gateway(gateway):
    if gateway.poll() is not None:
        return
    gateway.terminate()
    try:
        gateway.wait(timeout=2)
    except subprocess.TimeoutExpired:
        gateway.kill()
        gateway.wait(timeout=2)


@contextmanager
def launch_gateway(command, startup_timeout=STARTUP_TIMEOUT):
    started = time.monotonic()
    deadline = started + startup_timeout
    output = bytearray()
    phase = "startup announcement"
    port = None
    with tempfile.TemporaryFile() as diagnostics:
        gateway = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=diagnostics)
        try:
            try:
                port = read_endpoint(gateway, deadline, output)
                phase = "HTTP readiness"
                verify_ready(port, deadline)
                phase = "integration assertions"
                yield port
                assert gateway.poll() is None, "Studio gateway exited during the test"
            except BaseException:
                elapsed = time.monotonic() - started
                status = gateway.poll()
                try:
                    stop_gateway(gateway)
                except Exception as cleanup_error:
                    print(f"Studio cleanup also failed: {cleanup_error}", file=sys.stderr, flush=True)
                size = diagnostics.seek(0, os.SEEK_END)
                diagnostics.seek(max(0, size - 8192))
                stderr = diagnostics.read().decode("utf-8", errors="replace")
                print(f"Studio {phase} failed after {elapsed:.2f}s\n"
                      f"Python: {sys.version.split()[0]} | command: {command!r}\n"
                      f"exit before cleanup: {status!r} | exit after cleanup: {gateway.poll()!r}"
                      f" | announced port: {port!r}\nstdout: {bytes(output)!r}\nstderr: {stderr}",
                      file=sys.stderr, flush=True)
                raise
            else:
                stop_gateway(gateway)
        finally:
            gateway.stdout.close()


def studio_gateway(sql_port):
    return launch_gateway([sys.executable, "-X", "faulthandler", str(repo / "studio/server.py"),
                           "--port", "0", "--sql-port", str(sql_port)])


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
    index = schema["indexes"]["rows"][0][0]
    tree = request("/api/inspect?view=tree&index=" + index)[1]["rows"]
    assert tree[0]["leaf"] and tree[0]["keys"] == str(2**63 - 1)
    pages = request("/api/inspect?view=pages")[1]["rows"]
    assert pages[tree[0]["page"]]["type"] == "index_leaf"
    assert any(page["type"] == "heap" and page["live"] for page in pages)
    assert request("/api/inspect?view=frames")[1]["rows"][0]["frame"] == 0
    assert request("/api/inspect?view=buffer")[1]["rows"][0]["hits"] > 0
    assert request("/api/inspect?view=scheduler")[1]["rows"][0]["writer"] is False
    assert request("/api/inspect?view=sessions")[1]["rows"]
    assert request("/api/inspect?view=recovery")[1]["rows"] == []
    assert "opened" in {e["event"] for e in request("/api/inspect?view=transactions")[1]["rows"]}
    heap = next(page for page in pages if page["type"] == "heap" and page["live"])
    slots = request("/api/inspect?view=slots&index=" + str(heap["page"]))[1]["rows"]
    assert slots[0]["directory_offset"] == 32
    assert request("/api/inspect?view=slots&index=0")[0] == 400
    events = request("/api/inspect?view=redo")[1]["rows"]
    assert [e["event"] for e in events[:4]] == [
        "checkpoint_complete", "after_data_sync", "after_wal_publish", "before_wal_write"]
    assert request("/api/inspect?view=pages&offset=-1")[0] == 400
    assert request("/api/inspect?view=tree&index=missing")[0] == 400
    assert request("/api/inspect?view=frames", headers={"Sec-Fetch-Site": "cross-site"})[0] == 403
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
