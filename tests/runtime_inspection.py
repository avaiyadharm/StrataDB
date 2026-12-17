"""End-to-end checks against real scheduler, pages and crash recovery."""
import os
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from network_integration import DatabaseError, connect, server
from stratadb import ProtocolError


def until(predicate):
    end = time.monotonic() + 4
    while time.monotonic() < end:
        result = predicate()
        if result:
            return result
        time.sleep(.01)
    raise AssertionError("State transition timed out")


def scheduler(port):
    with (connect(port=port) as first, connect(port=port) as second, connect(port=port) as writer,
          connect(port=port) as late, connect(port=port) as observer, ThreadPoolExecutor(2) as pool):
        first.begin(True)
        second.begin(True)
        assert observer.inspect("scheduler")[0]["readers"] == 2
        pending = pool.submit(writer.begin)
        until(lambda: observer.inspect("scheduler")[0]["waiting"] == 1)
        queued = pool.submit(late.begin, True)
        until(lambda: observer.inspect("scheduler")[0]["waiting"] == 2)
        queue = {s["queue_position"]: s for s in observer.inspect("sessions") if s["state"] == "waiting"}
        assert queue[1]["mode"] == "write" and queue[2]["mode"] == "read"
        first.commit()
        second.rollback()
        pending.result(timeout=4)
        assert not queued.done()
        writer.commit()
        queued.result(timeout=4)
        late.close()
        until(lambda: not observer.inspect("scheduler")[0]["readers"])
        events = observer.inspect("transactions", limit=64)
        assert [e["event"] for e in reversed(events) if e["session"] == queue[1]["session"]][-5:] == [
            "requested", "admitted", "started", "committing", "committed"]
        assert {"closed", "rolled_back"} <= {e["event"] for e in events}
        assert queue[2]["session"] not in {s["session"] for s in observer.inspect("sessions")}


def tree(port):
    with connect(port=port, timeout=60) as db:
        db.execute("CREATE TABLE entries (id BIGINT PRIMARY KEY)")
        db.begin()
        for key in [-(2**63), *range(8500), 2**63 - 1]:
            db.execute("INSERT INTO entries VALUES (?)", (key,))
        db.commit()
        index = db.execute("SHOW INDEXES FROM entries").rows[0][0]
        root = db.inspect("tree", index=index)[0]
        assert root["truncated"] and root["has_more"] and root["depth"] == 0 and root["keys"]
        assert len(db.inspect("tree", index=index, offset=224)) == 32
        leaves = []
        for ordinal, page in enumerate(root["children"].split(", ")):
            branch = db.inspect("tree", index=f"{index}/{ordinal}", limit=64)
            assert branch[0]["page"] == int(page) and not branch[0]["truncated"]
            assert not branch[0]["leaf"] and branch[0]["depth"] == 1
            leaves.extend(branch[1:])
        keys = []
        for i, leaf in enumerate(leaves):
            assert leaf["leaf"] and leaf["depth"] == 2 and leaf["occupancy"] <= leaf["capacity"]
            assert leaf["next_leaf"] == (leaves[i+1]["page"] if i+1 < len(leaves) else None)
            keys.extend(map(int, leaf["keys"].split(", ")))
        assert keys == [-(2**63), *range(8500), 2**63-1]
        assert db.inspect("pages", offset=root["page"], limit=1)[0]["type"] == "index_internal"
        page = next(p for p in db.inspect("pages") if p["type"] == "heap" and p["live"])
        assert page["free_end"] - page["free_start"] == page["free_bytes"]
        for slot in db.inspect("slots", index=str(page["page"])):
            assert slot["directory_offset"] + 16 <= page["free_start"]
            if slot["length"]:
                assert page["free_end"] <= slot["payload_offset"] <= 4096 - slot["length"]
        for f in db.inspect("frames"):
            assert f["evictable"] == (f["page"] is not None and f["pins"] == 0)
        for view, arg in [("tree", index + "/999"), ("slots", "0"), ("slots", "-1")]:
            try:
                db.inspect(view, index=arg)
            except DatabaseError:
                continue
            raise AssertionError(arg)
        assert db.inspect("transactions", offset=128) == []


def replay(executable, path):
    with server(executable, path) as port, connect(port=port) as db:
        db.execute("CREATE TABLE journal (id INTEGER PRIMARY KEY)")
    for key, point in enumerate(("after_wal_publish", "after_data_page"), 1):
        with subprocess.Popen([executable, str(path), "0", "4"], stdout=subprocess.PIPE,
                              env=dict(os.environ, STRATADB_TEST_REDO_CRASH=point)) as process:
            try:
                with connect(port=int(process.stdout.readline().split()[1])) as db:
                    try:
                        db.execute("INSERT INTO journal VALUES (?)", (key,))
                    except (OSError, ProtocolError, EOFError):
                        pass
                assert process.wait(timeout=4) == 87
            finally:
                if process.poll() is None:
                    process.kill()
        for attempt in range(2):
            with server(executable, path) as port, connect(port=port) as db:
                assert db.query("SELECT id FROM journal ORDER BY id") == [(i,) for i in range(1, key+1)]
                assert db.query("SELECT id FROM journal WHERE id = ?", (key,)) == [(key,)]
                history = db.inspect("recovery")
                if attempt:
                    assert not history
                else:
                    assert [row["event"] for row in history] == ["started", "discovered", "validated", "complete"]
                    assert history[-1]["bytes"] > 4096 and history[-1]["pages"] >= 1
                    assert "after_data_sync" in [row["event"] for row in db.inspect("redo")]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        file = Path(temp) / "test.sdb"
        if sys.argv[2] == "replay":
            replay(sys.argv[1], file)
        else:
            with server(sys.argv[1], file) as port:
                {"scheduler": scheduler, "tree": tree}[sys.argv[2]](port)
