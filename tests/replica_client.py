"""Exercise the SDK over three live replica client endpoints."""
import socket
import struct
import sys
import tempfile
from pathlib import Path

from replica_processes import Replica, ports, wait_for

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "sdk/python/src"))
from stratadb import ClusterError, UnknownCommitOutcome, connect_cluster


def rejects(code, function, error_type=ClusterError):
    try:
        function()
    except error_type as error:
        assert error.code == code, error
        return error
    raise AssertionError(f"Expected {code}")


def main(executable):
    peers = ports()
    client_ports = ports(socket.SOCK_STREAM)
    while set(peers) & set(client_ports):
        client_ports = ports(socket.SOCK_STREAM)
    endpoints = [("127.0.0.1", p) for p in client_ports]
    with tempfile.TemporaryDirectory(prefix="stratadb-replica-client-") as root:
        nodes = {}

        def start(node):
            nodes[node] = Replica(executable, Path(root), node, peers, client_ports[node - 1])
            nodes[node].ready()

        def leader():
            matches = [node for node in nodes if client.status(endpoints[node - 1]).role == "leader"]
            return matches[0] if len(matches) == 1 else None

        try:
            with connect_cluster(endpoints) as client:
                for node in range(1, 4):
                    start(node)
                old = wait_for(leader)
                primary = endpoints[old - 1]
                follower = next(endpoint for endpoint in endpoints if endpoint != primary)
                with socket.create_connection(primary, timeout=5) as wire:
                    frame = struct.pack("!4sIII", b"SRDB", 1, 1, 91) + b"\x01"
                    for byte in frame:
                        wire.sendall(bytes((byte,)))
                    header = wire.makefile("rb").read(16)
                    assert struct.unpack("!4sIII", header)[-1] == 91
                with socket.create_connection(primary, timeout=5) as wire:
                    wire.sendall(struct.pack("!4sIII", b"SRDB", 1, 2049, 1))
                    assert wire.recv(1) == b""
                rejects("NOT_LEADER", lambda: client.mutate(follower, "create", "items"))
                rejects("REJECTED", lambda: client.mutate(primary, "create", "invalid;table"))
                assert client.mutate(primary, "create", "items").outcome == "COMMITTED"
                key = -(2**63)
                inserted = client.mutate(primary, "insert", "items", key, "initial")
                same_key = client.mutate(primary, "insert", "items", key, "ignored")
                assert same_key.outcome == "NO_CHANGE"
                confirmed = client.read(primary, "items")
                assert confirmed.rows == ((key, "initial"),)
                assert confirmed.consistency == "quorum" and confirmed.replica.index > inserted.replica.index
                rejects("NOT_LEADER", lambda: client.read(follower, "items"))

                nodes.pop(old).stop(crash=True)
                replacement = wait_for(leader)
                primary = endpoints[replacement - 1]
                updated = client.mutate(primary, "update", "items", key, "updated")
                start(old)
                wait_for(lambda: client.status(endpoints[old - 1]).replica.index >= updated.replica.index)
                local = client.read(endpoints[old - 1], "items", consistency="local")
                assert local.consistency == "local" and local.rows == ((key, "updated"),)

                for node in tuple(nodes):
                    if node != replacement:
                        nodes.pop(node).stop(crash=True)
                rejects("UNAVAILABLE", lambda: client.read(primary, "items"))
                rejects("UNKNOWN", lambda: client.mutate(primary, "insert", "items", 9, "uncertain"),
                        UnknownCommitOutcome)
                assert client.read(primary, "items", consistency="local").rows == ((key, "updated"),)
        finally:
            for replica in nodes.values():
                replica.stop(crash=True)
    print("Verified fragmented framing, typed mutations, failover, catch-up, quorum rejection, and unknown outcomes")


if __name__ == "__main__":
    main(sys.argv[1])
