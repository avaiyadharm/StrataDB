# Local replica experiment

Build with CMake and use three separate directories under a temporary or otherwise dedicated path. Start three terminals, using the same absolute cluster directory in each.

```sh
root=$(mktemp -d)
mkdir "$root/1" "$root/2" "$root/3"
printf '%s\n' "$root"
```

```sh
./build/stratadb_replica 1 "$root/1" 17431 17432 17433
./build/stratadb_replica 2 "$root/2" 17431 17432 17433
./build/stratadb_replica 3 "$root/3" 17431 17432 17433
```

Each command starts its own process and waits for operator input. Use a distinct terminal for each process. Set `root` to the printed path in all three terminals. The peer ports are loopback UDP. The operator sends lines on standard input.

| Command | Meaning |
| --- | --- |
| `status` | Node ID, role, term, known leader, last log index, commit index, durable applied index, dropped datagrams |
| `metrics` | Elections started, heartbeat attempts, dropped datagrams, published Raft image size, and leader progress as peer = next, matched |
| `create items` | Propose creating the fixed replica table |
| `insert items 1 value` | Propose inserting one row |
| `update items 1 new value` | Propose updating the value at that key |
| `delete items 1` | Propose deleting the row |
| `rows items` | Inspect up to 128 local rows with hex-encoded values |
| `snapshot` | Export the committed database of an identified replica at its applied index. See [local Raft snapshots](RAFT_SNAPSHOTS.md). |
| `compact` | Publish or reuse the idle identified leader’s current snapshot and compact its prefix |
| `boundary` | Included index, retained entries and successful installations in this process |
| `quit` | Close the operator loop. The data files remain. |

`status` and `metrics` report observations from the local node. A peer's match index is a replication observation, not a health or quorum-availability guarantee. The operator allows one pending proposal per node. Use `STATUS` or `PENDING` without interpreting them as write success. `COMMITTED` includes either `applied` or `no_change`.

The repeatable three-process experiment is:

```sh
ctest --test-dir build --output-on-failure -R '^replication\.processes$'
```

The test uses disposable directories and processes, verifies logical values across replicas, kills and restarts the original leader, and checks that a lone incumbent cannot commit a new write. Recovery tests separately terminate application at six local transaction boundaries. Docker Compose is outside this verified deployment. The current runner binds to loopback and is intended for one host.

## Structured client endpoints

The replica command accepts an optional final `CLIENT_PORT` argument. Start the same three nodes on peer ports `17431 17432 17433` with distinct TCP client ports such as `18431`, `18432`, and `18433`. For example:

```sh
./build/stratadb_replica 1 "$root/1" 17431 17432 17433 18431
```

The operator console and peer datagrams retain their formats. The TCP listener binds only to IPv4 loopback and serves one structured request per connection. See [Replica client protocol](REPLICA_CLIENT_PROTOCOL.md), [Python SDK](../sdk/python/README.md), and [StrataDB Studio](STUDIO.md).
