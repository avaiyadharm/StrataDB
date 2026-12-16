"""Exercise the real loopback server using the SDK and the framed protocol."""

import contextlib
import os
import select
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "clients"))
from stratadb import DatabaseError, connect

HEADER = struct.Struct("!BBHII")


@contextlib.contextmanager
def server(executable, file):
    process = subprocess.Popen([executable, str(file), "0", "8"], stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, text=True)
    failed = False
    try:
        ready, _, _ = select.select([process.stdout], [], [], 10)
        assert ready, "Server did not announce its port"
        line = process.stdout.readline().split()
        assert len(line) == 2 and line[0] == "READY", line
        yield int(line[1])
    except BaseException:
        failed = True
        raise
    finally:
        try:
            process.terminate()
            try:
                code = process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=3)
                raise
            if code != 0:
                raise AssertionError(process.stderr.read())
        except Exception as error:
            if not failed:
                raise
            print(f"Native test server cleanup also failed: {error}", file=sys.stderr, flush=True)
        finally:
            process.stdout.close()
            process.stderr.close()


def read_exact(sock, size):
    result = bytearray()
    while len(result) < size:
        chunk = sock.recv(size - len(result))
        if not chunk:
            raise AssertionError("Unexpected connection close")
        result.extend(chunk)
    return result


def frame(sock):
    version, kind, flags, request, size = HEADER.unpack(read_exact(sock, HEADER.size))
    assert version == 1 and flags == 0
    return kind, request, read_exact(sock, size)


def command(request, sql):
    payload = struct.pack("!I", len(sql)) + sql + struct.pack("!I", 0)
    return HEADER.pack(1, 1, 0, request, len(payload)) + payload


def checks(port, remote):
    dangerous = "O'Reilly; DROP TABLE entries; --"
    with connect(port=port) as writer, connect(port=port) as reader:
        writer.execute("CREATE TABLE entries (id INTEGER PRIMARY KEY, name VARCHAR(120), score DOUBLE, ok BOOLEAN)")
        assert writer.execute("INSERT INTO entries VALUES (?, ?, ?, ?)", (1, dangerous, 1.5, True)).affected == 1
        assert writer.query("SELECT * FROM entries WHERE id = ?", (1,)) == [(1, dangerous, 1.5, True)]
        assert writer.query("SELECT name FROM entries WHERE name = '?'", ()) == []
        assert writer.execute("INSERT INTO entries VALUES (2, ?, ?, ?)", ("other", None, False)).affected == 1
        writer.execute("ANALYZE entries")
        plan = writer.execute("EXPLAIN ANALYZE SELECT id FROM entries WHERE id = ?", (1,)).plan
        assert plan["estimated_table_rows"] == 2 and plan["actual"]["emitted"] == 1
        assert plan["steps"][0]["output_rows"] == plan["actual"]["scanned"]
        try:
            writer.execute("INSERT INTO entries VALUES (?, ?, ?, ?)", (1,))
        except DatabaseError as error:
            assert error.code == 2 and error.offset is not None
        else:
            raise AssertionError("Missing parameters accepted")
        writer.begin()
        writer.execute("UPDATE entries SET name = ?, score = ? WHERE id = ?", ("private", 9.25, 1))
        assert writer.query("SELECT name FROM entries WHERE id = ?", (1,)) == [("private",)]
        started = threading.Event()
        seen = []

        def concurrent_read():
            started.set()
            seen.extend(reader.query("SELECT name FROM entries WHERE id = ?", (1,)))

        thread = threading.Thread(target=concurrent_read)
        thread.start()
        assert started.wait(2)
        deadline = time.monotonic() + 3
        with connect(port=port) as monitor:
            while monitor.telemetry()["waiting_sessions"] < 1 and time.monotonic() < deadline:
                time.sleep(0.01)
            assert monitor.telemetry()["waiting_sessions"] >= 1
            state = monitor.inspect("scheduler")[0]
            assert state["writer"] and state["waiting"] >= 1
        writer.close()
        thread.join(5)
        assert not thread.is_alive() and seen == [(dangerous,)], seen
        params = [3, "persisted", -2.0, True]
        assert reader.execute("INSERT INTO entries VALUES (?, ?, ?, ?)", params).affected == 1
        iterator = reader.stream("SELECT id FROM entries ORDER BY id")
        assert next(iterator) == (1,)
        iterator.close()

    with socket.create_connection(("127.0.0.1", port), timeout=5) as raw:
        payload = command(1, b"SELECT id FROM entries WHERE id = 1")
        for byte in payload:
            raw.sendall(bytes([byte]))
        raw.sendall(command(2, b"SELECT id FROM entries WHERE id = 2") + command(3, b"SHOW TABLES"))
        for request in (1, 2, 3):
            assert frame(raw)[:2] == (16, request)
            assert frame(raw)[:2] == (17, request)
            assert frame(raw)[:2] == (18, request)
    with socket.create_connection(("127.0.0.1", port), timeout=5) as raw:
        raw.sendall(HEADER.pack(1, 1, 0, 1, 1024 * 1024 + 1))
        assert raw.recv(1) == b""
    with socket.create_connection(("127.0.0.1", port), timeout=5) as raw:
        raw.sendall(HEADER.pack(1, 9, 0, 4, 0))
        assert frame(raw)[:2] == (19, 4)
    result = subprocess.run([remote, str(port), "SELECT name FROM entries WHERE id=3"],
                            check=True, text=True, capture_output=True, timeout=10)
    assert result.stdout.splitlines() == ["name", "persisted"], result
    plan = subprocess.run([remote, str(port), "EXPLAIN ANALYZE SELECT id FROM entries WHERE id=3"],
                          check=True, text=True, capture_output=True, timeout=10)
    assert "emitted=1" in plan.stdout
    with connect(port=port) as reader:
        metrics = reader.telemetry()
        assert metrics["requests"] > 10 and metrics["rows"] > 5 and metrics["errors"] >= 2


def main(executable, remote):
    with tempfile.TemporaryDirectory(prefix="stratadb-tcp-") as directory:
        file = Path(directory) / "net.sdb"
        with server(executable, file) as port:
            checks(port, remote)
            uncommitted = connect(port=port)
            uncommitted.begin()
            uncommitted.execute("INSERT INTO entries VALUES (4, 'discard', 1.0, true)")
        uncommitted.close()
        with server(executable, file) as port, connect(port=port) as connection:
            assert connection.query("SELECT name FROM entries WHERE id = ?", (3,)) == [("persisted",)]
            assert connection.query("SELECT id FROM entries WHERE id = ?", (4,)) == []
    print("TCP framing, typed binding, streaming, telemetry, disconnect rollback and reopen passed")


if __name__ == "__main__":
    main(*sys.argv[1:])
