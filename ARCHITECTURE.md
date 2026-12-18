# StrataDB architecture

StrataDB is a C++20 relational database project. The storage layer exposes a public C++ API. The heap stores encoded records in one local database file.

| Layer | Boundary and ownership |
| --- | --- |
| Record codec | Encodes and decodes typed records with explicit tags and byte ordering. Owns no disk resources. |
| Disk manager | Owns an exclusively locked POSIX file descriptor. Assigns page IDs, validates checksums and page types, and performs complete positional I/O. |
| Slotted page | Owns a 4096-byte image. Maintains the slot directory and compacts payload bytes while keeping slot IDs stable. |
| Heap file | Uses the shared buffer pool. Maintains an in-memory free-space directory reconstructed at open and resolves record IDs, including relocated records. |
| Buffer pool | Shares pinned frames and page latches between the heap and indexes. Uses LRU or CLOCK and writes dirty pages through the disk manager. |
| B+ Tree | Persists integer-key entries in typed pages. Stores the root in an anchor and links leaves for ordered traversal. |
| Query planner and executor | Uses catalog statistics to choose scan and join access paths. Enforces a query-wide budget for retained operator state. |
| TCP server | Owns the loopback listener and maps each connection onto a session. Uses the same admission and commit path as embedded SQL. |

The storage engine uses fixed 4096-byte pages and explicit synchronization. Heap mutations write through the pool, while index pages can remain dirty until eviction or a flush. Full-page checksums detect invalid data on read. Recovery of damaged pages requires a valid copy. Heap updates that outgrow their page leave an address in the original slot and move bytes into an internal slot on another page. The heap validates the address graph on open. Raw storage operations touching multiple pages use the original synchronization boundary. Embedded relational transactions commit through the physical redo log. A file that reports an I/O error during mutation should be closed and inspected before further writes.

A raw storage pool supports one legacy heap owner and multiple index anchors. A relational file supports the catalog and multiple table heaps through one pool. Each heap serializes access through its owning caller, while each index serializes operations internally. Callers synchronize before relying on persistence. An exclusive advisory lock prevents a second cooperating process from opening the same file. The operating system releases the lock when the file descriptor closes. Raw disk pages can be freed and reused by the disk manager. The heap retains its pages and does not reuse slot IDs, so a deleted record ID cannot refer to a later insertion.

See [transactions and recovery](docs/TRANSACTIONS.md), [embedded relational design](docs/RELATIONAL_DESIGN.md) and the [SQL subset](docs/SQL_GRAMMAR.md).

## Implementation and verification

| Area | Implementation | Verification gate |
| --- | --- | --- |
| Storage engine | POSIX disk I/O, page format, slotted pages, record codec, heap and CI | CRUD across page boundaries, exact record IDs across reopen, and rejection of corrupted files |
| Buffer pool and indexing | Shared page cache, RAII guards, LRU and CLOCK, persistent integer B+ Tree | Reopen index and compare randomized operations with a reference container |
| SQL execution | Catalog, SQL parser, planner, execution and EXPLAIN | Execute supported SQL against the custom heap and validate results |
| Transactions and recovery | Serialized writes, physical redo and synchronous checkpoints. The server retains a bounded history of redo and recovery events. | Process crash tests and documented isolation guarantees |
| Server and clients | Loopback TCP, remote CLI, typed Python SDK, streaming and runtime counters. The management gateway supports authenticated HTTPS. Native endpoints assume trusted loopback clients. | End-to-end client workflows and frame validation |
| Replication | Fixed three-node Raft, atomic clustered SQL within the supported subset, persistent retry receipts and cluster identity, local snapshot export, and a verified consensus-core compaction boundary. Identified local clusters support leader compaction and automatic peer installation. Multi-host operation remains open. | Seeded partition tests, three-process failover, database recovery, snapshot corruption and boundary restart tests |
| Native inspection | SQL catalog, structured plans, runtime counters and replica roles, positions and leader progress. Inspection includes B+ Tree nodes, page summaries, buffer frames, scheduler counters and snapshot positions. The server exposes bounded lifecycle events and startup replay counts. | Engine-backed metadata and process integration tests |
| Studio | Local read-only SQL, catalog, structured plan output, and live replica views. A live Chrome walkthrough covered selectable steps, heap slots, frames and tree navigation. | Studio HTTP integration and startup tests |
| Performance and packaging | Storage, query and replication benchmarks and a local walkthrough. The authenticated supervisor passed host smoke tests. Hosted Ubuntu verified the browser scripts and both container modes at [9decb52](https://github.com/avaiyadharm/StrataDB/actions/runs/50033686051). | Reproducible commands, measured results and deployment smoke tests |

See [shared page ownership and index invariants](docs/BUFFER_AND_INDEX.md) and [measured storage workloads](docs/BENCHMARKS.md).

## Development standards

Use C++20 without compiler extensions. Build with warnings enabled on Apple Clang, Clang or GCC. Use four spaces and explicit fixed-width fields in the disk format. Run CTest for each storage change and use an AddressSanitizer and UndefinedBehaviorSanitizer build for local verification. Linux and macOS CI should run from clean build directories.

See [replicated application and durability](docs/DISTRIBUTED_ARCHITECTURE.md) and [consensus and peer protocol](docs/RAFT_CONSENSUS.md).

## Standalone execution and observation

In the Compose configuration only the authenticated gateway is published on host loopback. The native clients, SQL server and optional replicas share a trusted network namespace. The browser sees bounded JSON projections of engine state.

```mermaid
flowchart TD
    UI["Studio"] -->|HTTPS| Gateway["Read-only gateway"]
    Gateway --> Client["Python SDK"]
    Client -->|TCP| Session["Native session"]
    Session --> Scheduler["FIFO admission"]
    Scheduler --> Plan["Statistics and cost-based planner"]
    Plan --> Exec["SQL operators"]
    Exec --> Heap["Slotted heap"]
    Exec --> Index["B+ Tree"]
    Heap --> Pool["Guarded buffer frames"]
    Index --> Pool
    Pool --> Overlay["Private write overlay"]
    Overlay --> Redo["Published physical redo"]
    Redo --> Sync["Apply pages and sync"]
    Sync --> Retire["Retire redo"]
    Session --> Inspect["Inspection request"]
    Inspect --> Scheduler
    Inspect --> Pool
    Inspect --> Index
```

The write path shows commit ordering. A clean read does not publish redo. The scheduler and frame views copy metadata under their own locks. A session never retains another session's address for telemetry.

## Replicated state and snapshots

```mermaid
flowchart TD
    SDK["Replica client"] --> Leader["Identified leader"]
    Leader --> Log["Durable Raft log"]
    Log --> Majority["Majority replication"]
    Majority --> Apply["Apply committed batch"]
    Apply --> Receipt["Rows, request receipt and applied index"]
    Receipt --> Capture["Snapshot at applied index"]
    Capture --> Compact["Compact prefix and retain suffix"]
    Compact --> Transfer["Chunked UDP and acknowledgments"]
    Transfer --> Verify["Validate and rebind recipient"]
    Verify --> Generation["Private generation and local archive"]
    Generation --> Publish["Atomic Raft state replacement"]
    Publish --> Resume["Open selected generation and apply suffix"]
```

The standalone and replicated stores are independent. Each replica serializes application. Snapshot transfer is used for peers behind the compacted boundary. The diagrams describe control and data dependencies. Only telemetry from a running process describes observed events.
