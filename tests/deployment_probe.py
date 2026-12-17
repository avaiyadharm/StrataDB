"""Run on the host or inside a disposable Compose service, never against user data."""
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path("sdk/python/src").resolve()))
from stratadb import connect, connect_cluster

action, mode = sys.argv[1:]
assert action in ("seed", "check") and mode in ("single", "cluster")
with connect(port=7432) as db:
    if action == "seed":
        db.execute("CREATE TABLE durable (id BIGINT PRIMARY KEY)")
        db.execute("INSERT INTO durable VALUES (42)")
    assert db.query("SELECT id FROM durable") == [(42,)]
if mode == "cluster":
    endpoints = [("127.0.0.1", port) for port in (18431, 18432, 18433)]
    with connect_cluster(endpoints) as cluster:
        primary, = [ep for ep in endpoints if cluster.status(ep).role == "leader"]
        if action == "seed":
            batch = [("CREATE TABLE persisted (id BIGINT PRIMARY KEY, amount INTEGER)", ()),
                     ("INSERT INTO persisted VALUES (?, ?)", (7, 19))]
            assert cluster.execute_batch(primary, "deployment", 1, batch).outcome == "COMMITTED"
        query = "SELECT * FROM persisted"
        result = cluster.read_sql(primary, query)
        assert result.rows == ((7, 19),)
        for endpoint in endpoints:
            position = cluster.snapshots(endpoint)
            assert position["index"] == 0 and len(position["sending"]) == 3
            end = time.monotonic() + 5
            while cluster.status(endpoint).replica.index < result.replica.index and time.monotonic() < end:
                time.sleep(.05)
            assert cluster.read_sql(endpoint, query, consistency="local").rows == ((7, 19),)
