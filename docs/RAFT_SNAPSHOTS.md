# Local Raft snapshots

An identified replica can export its committed database from the operator console. Start the local cluster with the same [cluster UUID](CLUSTER_IDENTITY.md) on all replicas, commit a write, and enter `snapshot` on the desired node. A node can export after it has applied a nonzero committed index in its current process. This also applies after a restart.

The command prints `SNAPSHOT <uuid> <node> <index> <term> <database-bytes>` and publishes `snapshot-<index>.raftsnap` in that replica's directory. The term is the term of the entry at the captured index. Both leader and follower exports describe the exporting replica's own applied position.

Verify the saved file's envelope, checksum, and source identity offline. Supply the UUID and node number printed by the exporting replica.

```sh
./build/stratadb_replica --inspect-snapshot "$root/1/snapshot-3.raftsnap" \
  b8fcc430-5c2c-4480-a44c-6c105919adc2 1
```

## Capture and publication

The replica loop serializes Raft application and snapshot capture. The storage engine reads the committed pages from its locked database descriptor. Each page passes the native checksum and page ID checks before export. The snapshot includes the physical metadata, table and index pages, and the catalog containing cluster identity, applied progress, and durable request receipts. Redo checkpointing finishes before a write advances the in-process apply position.

```mermaid
flowchart TD
    A[Raft applies a committed entry] --> B[Native redo checkpoints the database]
    B --> C[Replica matches the applied database index to the Raft entry term]
    C --> D[Storage reads validated pages from the locked descriptor]
    D --> E[Snapshot is checksummed and published in the replica directory]
```

The versioned binary format stores a magic value, version, cluster UUID, source node, applied index, term, payload length, native database bytes, and a 64-bit FNV-1a checksum over the header and database bytes. Its numeric fields are little-endian. The checksum detects accidental damage. Snapshot files contain the database contents and require the same access controls as the live database.

Publication writes a private temporary file in the replica directory, syncs it, links it under its final name without replacing an existing file, removes the staging name, and syncs the directory before reporting success. A failed export before publication leaves previously published snapshots available. A crash may leave a staging file whose name starts with `.snapshot.pending.`. A directory sync error leaves publication durability uncertain. Inspect the published file before relying on it.

The current implementation supports databases up to 64 MiB. Capture buffers the database and temporarily pauses the replica event loop while reading and writing the image. Operators manage retention. The consensus core can persist a [verified snapshot boundary](RAFT_CONSENSUS.md#snapshot-boundaries-in-the-consensus-core) and restart at that boundary when its owning database is available. The replica runner retains its full log while peer transfer and installation remain pending.

## Regression coverage

Run `ctest --test-dir build -R 'replication\.(snapshot|sql)$' --output-on-failure`. The native test verifies capture at the committed boundary, rejects mismatched identity and damaged or truncated files, exercises an interrupted export and a retry, and reopens the archived database in isolation to verify indexed data and request deduplication. The process test captures and verifies a snapshot through the operator interface.

On macOS 26.6.2 x86-64 with Apple Clang 21, all 46 tests passed in Debug, Release, and a combined AddressSanitizer and UndefinedBehaviorSanitizer build using the local CTest runner. The hosted four-job workflow is configured to require the new snapshot test.

## Local performance

Build the test target in Release mode, then run `./build/tests/stratadb_replication_tests snapshot_benchmark`. The benchmark seeds 1,024 indexed rows, then alternates durable local snapshot creation and offline verification over 20 samples. The native database image was 1,544,192 bytes.

| Operation | Median | 95th percentile |
| --- | ---: | ---: |
| Capture, checksum, and durable publication | 9.04 ms | 9.59 ms |
| Read and verify the saved snapshot | 2.79 ms | 3.06 ms |
