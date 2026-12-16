"""Exercise real peer transfer, compaction, generation recovery and replicated retries."""
import os
import socket
import sys
import tempfile
import time
from pathlib import Path

from replica_processes import Replica, leader, ports, wait_for

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "sdk/python/src"))
from stratadb import connect_cluster

UUID = "bd545505-b52a-4136-a152-8816e743ca36"


def control(node, command):
    node.send(command)
    return node.get().split()


def main(executable, crash=False):
    peers = ports()
    clients = ports(socket.SOCK_STREAM)
    while set(peers) & set(clients):
        clients = ports(socket.SOCK_STREAM)
    endpoints = [("127.0.0.1", port) for port in clients]
    nodes = {}
    with tempfile.TemporaryDirectory() as directory, connect_cluster(endpoints) as client:
        def start(i):
            nodes[i] = Replica(executable, Path(directory), i, peers, clients[i - 1], UUID)
            nodes[i].ready()

        def stop(i):
            nodes.pop(i).stop(crash=True)

        def write(node, name, sql):
            result = client.execute_batch(endpoints[node.node - 1], name, 1, [(sql, ())])
            assert result.outcome == "COMMITTED"
            return result.replica.index

        def rows(i):
            return client.read_sql(endpoints[i - 1], "SELECT * FROM items WHERE amount >= 0 ORDER BY id",
                                   consistency="local").rows

        try:
            if not crash:
                os.environ["STRATADB_TEST_SNAPSHOT_LOSS"] = "1"
            for i in (1, 2, 3):
                start(i)
            primary = wait_for(lambda: leader(nodes))
            created = write(primary, "schema", "CREATE TABLE items (id BIGINT PRIMARY KEY, amount INTEGER)")
            wait_for(lambda: all(n.status()[3] >= created for n in nodes.values()))
            offline = next(i for i in nodes if i != primary.node)
            stop(offline)
            write(primary, "index", "CREATE INDEX amount_idx ON items(amount)")
            insert = "INSERT INTO items VALUES (1, 23)"
            index = write(primary, "insert", insert)
            state = primary.directory / "state.raft"
            before = state.stat().st_size
            assert control(primary, "compact") == ["COMPACTED", str(index)]
            after = state.stat().st_size
            assert after < before
            suffix = write(primary, "suffix", "INSERT INTO items VALUES (2, 45)")
            # Crash once on either side of the single authoritative state-file publication.
            for point in (("before_publish", "after_publish") if crash else ()):
                os.environ["STRATADB_TEST_INSTALL_CRASH"] = point
                try:
                    start(offline)
                finally:
                    del os.environ["STRATADB_TEST_INSTALL_CRASH"]
                assert nodes[offline].process.wait(timeout=8) == 89
                stop(offline)
                state_bytes = (Path(directory) / str(offline) / "state.raft").read_bytes()
                assert (b"generation-" in state_bytes) == (point == "after_publish")
            started = time.monotonic()
            start(offline)
            wait_for(lambda: nodes[offline].status()[3] >= suffix)
            elapsed = time.monotonic() - started
            assert control(nodes[offline], "boundary") == ["BOUNDARY", str(index), "1", "0" if crash else "1"]
            assert rows(offline) == ((1, 23), (2, 45))
            print(f"state_bytes={before}->{after} restart_to_suffix_ms={elapsed * 1000:.2f}")
            stop(offline)
            start(offline)
            assert rows(offline) == ((1, 23), (2, 45))
            wait_for(lambda: nodes[offline].status()[3] >= suffix)
            if not crash:
                stop(offline)
                newer = write(primary, "repeat", "UPDATE items SET amount = 23 WHERE id = 1")
                assert control(primary, "compact") == ["COMPACTED", str(newer)]
                start(offline)
                wait_for(lambda: nodes[offline].status()[3] >= newer)
                assert len(list(nodes[offline].directory.glob("generation-*/replica.sdb"))) == 1
                assert len(list(primary.directory.glob("snapshot-*.raftsnap"))) == 1
                assert rows(offline) == ((1, 23), (2, 45))
            stop(primary.node)
            successor = wait_for(lambda: leader(nodes))
            write(successor, "insert", insert)
            updated = write(successor, "update", "UPDATE items SET amount = 99 WHERE id = 1")
            start(primary.node)
            wait_for(lambda: all(n.status()[3] >= updated for n in nodes.values()))
            for i in nodes:
                assert rows(i) == ((1, 99), (2, 45))
        finally:
            os.environ.pop("STRATADB_TEST_SNAPSHOT_LOSS", None)
            for i in tuple(nodes):
                stop(i)


if __name__ == "__main__":
    main(sys.argv[1])
    main(sys.argv[1], crash=True)
