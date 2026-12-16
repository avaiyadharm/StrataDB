"""Verify replicated SQL, persistent request receipts, and isolated local clusters."""
import shutil
import socket
import subprocess
import sys
import tempfile
import json
import threading
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import Request, urlopen

from replica_processes import Replica, ports, wait_for

repo = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(repo))
from studio.server import StudioServer
from stratadb import ClusterError, connect_cluster

CLUSTER = "b8fcc430-5c2c-4480-a44c-6c105919adc2"
FOREIGN = "c154551e-039c-43b3-8459-c2e76c735349"


def rejects(code, operation):
    try:
        operation()
    except ClusterError as error:
        assert error.code == code, str(error)
    else:
        raise AssertionError(f"Expected {code}")


def check_studio(endpoint, replica_ports):
    with StudioServer(0, 7432, replica_ports) as studio:
        thread = threading.Thread(target=studio.serve_forever)
        thread.start()
        try:
            url = studio.origin + "/api/replica/sql"
            headers = {"Content-Type": "application/json"}
            payload = {"port": endpoint[1], "consistency": "quorum", "sql": "SELECT id FROM inventory ORDER BY id"}
            with urlopen(Request(url, json.dumps(payload).encode(), headers), timeout=7) as response:
                result = json.load(response)
                assert result["consistency"] == "quorum" and result["columns"] == ["id"]
                assert result["rows"] == [[2], [str(2**63 - 1)]]
            payload["sql"] = "DELETE FROM inventory"
            try:
                urlopen(Request(url, json.dumps(payload).encode(), headers), timeout=7)
            except HTTPError as error:
                assert error.code == 400
                error.close()
            else:
                raise AssertionError("Studio accepted a replica write")
        finally:
            studio.shutdown()
            thread.join()


def main(executable):
    peer_ports = ports()
    client_ports = ports(socket.SOCK_STREAM)
    while set(peer_ports) & set(client_ports):
        client_ports = ports(socket.SOCK_STREAM)
    endpoints = [("127.0.0.1", port) for port in client_ports]
    with tempfile.TemporaryDirectory(prefix="stratadb-identified-sql-") as root:
        root = Path(root)
        active = {}

        def start(node, namespace=CLUSTER, directory=root):
            active[node] = Replica(executable, directory, node, peer_ports, client_ports[node - 1], namespace)
            active[node].ready()

        def stop(node):
            active.pop(node).stop(crash=True)

        def leader(client):
            leaders = [i for i, endpoint in enumerate(endpoints, 1)
                       if i in active and client.status(endpoint).role == "leader"]
            return leaders[0] if len(leaders) == 1 else None

        initial = [
            ("CREATE TABLE inventory (id BIGINT PRIMARY KEY, name VARCHAR(80) NOT NULL, quantity INTEGER)", ()),
            ("INSERT INTO inventory VALUES (?, ?, ?)", (2**63 - 1, "Keyboard", 11)),
            ("INSERT INTO inventory VALUES (?, ?, ?)", (2, "Monitor", 7)),
            ("CREATE INDEX quantity_idx ON inventory(quantity)", ()),
        ]
        rejected = [
            ("UPDATE inventory SET quantity = ? WHERE id = ?", (99, 2)),
            ("INSERT INTO inventory VALUES (?, ?, ?)", (2, "duplicate primary key", 3)),
        ]
        try:
            with connect_cluster(endpoints) as client:
                foreign_root = root / "foreign"
                foreign_root.mkdir()
                start(1)
                start(2, FOREIGN, foreign_root)
                def foreign_contact():
                    statuses = [client.status(endpoints[i]) for i in (0, 1)]
                    return statuses if all(status.dropped_datagrams > 0 for status in statuses) else None

                statuses = wait_for(foreign_contact)
                assert all(status.role != "leader" for status in statuses)
                assert all(status.dropped_datagrams > 0 for status in statuses)
                stop(2)
                start(2)
                start(3)
                primary = wait_for(lambda: leader(client))
                endpoint = endpoints[primary - 1]
                committed = client.execute_batch(endpoint, "integration", 1, initial)
                assert committed.outcome == "COMMITTED"
                assert client.execute_batch(endpoint, "integration", 1, initial).outcome == "COMMITTED"
                rejects("IDENTITY_CONFLICT", lambda: client.execute_batch(endpoint, "integration", 1, rejected))
                rejects("SEQUENCE_GAP", lambda: client.execute_batch(endpoint, "integration", 3, rejected))
                rejects("REJECTED", lambda: client.execute_batch(endpoint, "integration", 2, rejected))
                rejects("REJECTED", lambda: client.execute_batch(endpoint, "integration", 2, rejected))
                rejects("STALE_REQUEST", lambda: client.execute_batch(endpoint, "integration", 1, initial))
                expected = ((2, "Monitor", 7), (2**63 - 1, "Keyboard", 11))
                read = client.read_sql(endpoint, "SELECT * FROM inventory WHERE quantity > ? ORDER BY id", (5,))
                assert read.columns == ("id", "name", "quantity") and read.rows == expected
                assert read.consistency == "quorum" and read.replica.index > committed.replica.index
                operator = active[primary]
                operator.send("snapshot")
                record = operator.get().split()
                assert record[:3] == ["SNAPSHOT", CLUSTER, str(primary)]
                assert int(record[3]) == read.replica.index and int(record[5]) % 4096 == 0
                snapshot = operator.directory / f"snapshot-{record[3]}.raftsnap"
                checked = subprocess.run(
                    [executable, "--inspect-snapshot", str(snapshot), CLUSTER, str(primary)],
                    capture_output=True, text=True, timeout=6, check=True)
                assert checked.stdout.split() == record
                check_studio(endpoint, client_ports)
                rejects("REJECTED", lambda: client.read_sql(endpoint, "DROP TABLE inventory"))
                rejects("REJECTED", lambda: client.execute_batch(
                    endpoint, "integration", 3, [("UPDATE inventory SET quantity = quantity + 1 WHERE id = 2", ())]))
                proof = [("CREATE TABLE replay_proof (id BIGINT PRIMARY KEY)", ())]
                assert client.execute_batch(endpoint, "leader-switch-proof", 1, proof).outcome == "COMMITTED"
                stop(primary)
                replacement = wait_for(lambda: leader(client))
                successor = endpoints[replacement - 1]
                rejects("REJECTED", lambda: client.execute_batch(successor, "integration", 2, rejected))
                assert client.execute_batch(successor, "leader-switch-proof", 1, proof).outcome == "COMMITTED"
                changed = [("UPDATE inventory SET quantity = ? WHERE id = ?", (4, 2))]
                assert client.execute_batch(successor, "integration", 3, changed).outcome == "COMMITTED"
                assert client.read_sql(successor, "SELECT quantity FROM inventory WHERE id = ?", (2,)).rows == ((4,),)

                wrong = subprocess.run(
                    [executable, str(primary), str(root / str(primary)), *map(str, peer_ports),
                     "--cluster-id", FOREIGN], input="", capture_output=True, text=True, timeout=6)
                assert wrong.returncode != 0 and "UUID differs" in wrong.stderr, wrong.stderr
                mixed = root / "mixed"
                mixed.mkdir()
                shutil.copyfile(root / str(primary) / "state.raft", mixed / "state.raft")
                shutil.copyfile(foreign_root / "2" / "replica.sdb", mixed / "replica.sdb")
                wrong_db = subprocess.run(
                    [executable, str(primary), str(mixed), *map(str, peer_ports), "--cluster-id", CLUSTER],
                    input="", capture_output=True, text=True, timeout=6)
                assert wrong_db.returncode != 0 and "database UUID or node differs" in wrong_db.stderr, wrong_db.stderr
                start(primary)
                wait_for(lambda: client.read_sql(endpoints[primary - 1],
                                                 "SELECT quantity FROM inventory WHERE id = 2",
                                                 consistency="local").rows == ((4,),))
                for node in tuple(active):
                    if node != replacement:
                        stop(node)
                rejects("UNAVAILABLE", lambda: client.read_sql(successor, "SELECT * FROM inventory"))
                assert client.read_sql(successor, "SELECT quantity FROM inventory WHERE id = 2",
                                       consistency="local").rows == ((4,),)
        finally:
            for replica in active.values():
                replica.stop(crash=True)
    print("Verified cluster UUID isolation, atomic SQL, quorum reads, durable rejections, failover and catch-up")


if __name__ == "__main__":
    main(sys.argv[1])
