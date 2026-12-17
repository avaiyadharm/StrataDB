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

The current implementation supports databases up to 64 MiB. Capture buffers the database and temporarily pauses the replica event loop while reading and writing the image. Operators manage retention. The consensus core can persist a [verified snapshot boundary](RAFT_CONSENSUS.md#snapshot-boundaries-in-the-consensus-core) and restart at that boundary when its owning database is available. An identified leader can now compact explicitly and send the archive to lagging members.

## Regression coverage

Run `ctest --test-dir build -R 'replication\.(snapshot|sql)$' --output-on-failure`. The native test verifies capture at the committed boundary, rejects mismatched identity and damaged or truncated files, exercises an interrupted export and a retry, and reopens the archived database in isolation to verify indexed data and request deduplication. The process test captures and verifies a snapshot through the operator interface.

On macOS 26.6.2 x86-64 with Apple Clang 21, all 46 tests passed in Debug, Release, and a combined AddressSanitizer and UndefinedBehaviorSanitizer build using the local CTest runner. The hosted four-job workflow is configured to require the new snapshot test.

## Local performance

Build the test target in Release mode, then run `./build/tests/stratadb_replication_tests snapshot_benchmark`. The benchmark seeds 1,024 indexed rows, then alternates durable local snapshot creation and offline verification over 20 samples. The native database image was 1,544,192 bytes.

| Operation | Median | 95th percentile |
| --- | ---: | ---: |
| Capture, checksum, and durable publication | 9.04 ms | 9.59 ms |
| Read and verify the saved snapshot | 2.79 ms | 3.06 ms |

## Receiver staging

The native `DatabaseMachine::stage_snapshot` API accepts a completed archive, the expected leader-supplied boundary, a cluster UUID, and the receiver's membership. The caller is responsible for checking the current leader, term and freshness before publication. The API requires a distinct source voter, verifies the envelope against the expected boundary, and creates a private directory under the receiver root. It writes the image to a new database file and opens it through the native storage engine. It checks the archived identity, catalog progress and database structure, then updates the identity record using the staged database's own redo transaction. The receiver reopens and validates the resulting file before synchronizing both directories.

The returned directory is an inactive candidate. Its database now carries the receiver's identity. The source envelope checksum applies to the original archive. A local snapshot for subsequent export must carry the local identity and a newly calculated checksum. A caught staging error triggers best-effort cleanup of that attempt's directory. A process crash can leave an unreferenced generation. Directory presence alone never selects a live database. The runner selects a generation using its durable Raft state.

See the [release checklist](RELEASE_CHECKLIST.md) for the remaining integration and failure tests.

## Live compaction and recovery

Use `compact` on an idle identified leader. The command creates or reuses the immutable archive at the current database position. It persists the boundary and retained suffix before reporting success. Use `boundary` on each node to inspect the included index, retained entry count and process-local install count. The active archive resides beside the active database, which can be inside a generation directory after installation. Back up the whole replica directory with the service stopped. Older binaries cannot read state format 4.

When a follower needs a discarded entry, the leader sends a stop-and-wait stream on its existing loopback peer socket. Each packet starts with the 36-byte cluster UUID and SNP1 magic. Little-endian fields carry sender and recipient (u32), election term, included index and term, database byte length, archive checksum and offset (u64), then a one-byte acknowledgment flag. Data packets carry up to 3500 bytes. The total includes the 84-byte archive overhead. The receiver accepts one incoming stream, writes consecutive bytes only, and acknowledges the next offset. Each peer has at most one outgoing chunk in flight. The sender retries after 60 ms. An inactive receiver expires after two seconds and requests a restart at offset zero. The peer protocol assumes trusted loopback members.

The receiver opens and validates the private generation and creates a new archive with its local identity. The local archive checksum therefore differs from the transfer checksum. The owner serializes installation with database operations. It retains a suffix only if the local boundary term matches. The atomic state-file replacement publishes the new generation name together with its local snapshot boundary and suffix. A crash before publication leaves the previous database selected. A crash after publication selects the new directory with its own redo path. After the durable save the process swaps database owners before acknowledging completion. A repeated transfer at an already covered index prompts an ordinary log probe. Only a successful log acknowledgment advances the peer match index.

Transfer uses bounded datagrams, but final verification, re-export and publication are synchronous. Large images can delay elections and callbacks. The 64 MiB database limit applies to each image. After a durable replacement, the owner cancels superseded sends and retires the previous boundary archive after verifying its source, index, term, length and checksum. After installation it retires the previous selected generation’s database while still holding its lock. The original root database is retained. Directory removal succeeds only for empty directories. Historical exports outside this policy, failed cleanup and crash orphans still require manual retention management. After 16 sends without progress the sender waits 500 ms and restarts at offset zero. A terminal reply prompts a fresh log probe even if the sender restarted at zero. Avoid removing files from active replica directories.

## Retention and fault boundaries

The local runner marks an internally produced archive with a second hard link named `.owned-INDEX`. It never claims a pre-existing operator export. Retirement checks the link and verified boundary before unlinking. A private generation has a `.candidate` record containing its original index and database inode. The durable consensus file alone selects the generation. Preserve hard links and hidden files when moving replica storage. A copy with different inodes can require manual retention.

On startup the runner holds the consensus lock, has verified the selected boundary and has no outgoing transfers. It skips the selected directory and conservatively reclaims unchanged inactive candidates only if their index is covered, both archive names identify the same file, the member identity and checksum validate, the database inode agrees, an exclusive lock succeeds, all database bytes match the verified image and no extra files are present. A missing marker, unverified file, interrupted unlink, WAL, independent export or pre-archive crash can leave files for offline review. The original root database stays in place. No age-based sweep runs. This assumes a trusted private replica directory.

The test-only runner interrupts publication on both sides of the state switch, before candidate cleanup, during the first suffix page write and after application. Controlled ENOSPC errors cover receive staging, a partial generation write, a partly written archive, pending metadata before rename and the start of suffix WAL output. These tests do not emulate actual disk exhaustion, power loss, or every possible fsync failure. Production builds with BUILD_TESTING off omit the hooks.
