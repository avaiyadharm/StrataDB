# StrataDB architecture

StrataDB is a C++20 relational database project. The storage layer exposes a public C++ API. The heap stores encoded records in one local database file.

| Layer | Boundary and ownership |
| --- | --- |
| Record codec | Encodes and decodes typed records with explicit tags and byte ordering. Owns no disk resources. |
| Disk manager | Owns an exclusively locked POSIX file descriptor. Assigns page IDs, validates checksums and page types, and performs complete positional I/O. |
| Slotted page | Owns a 4096-byte image. Maintains the slot directory and compacts payload bytes while keeping slot IDs stable. |
| Heap file | Owns the disk manager. Maintains an in-memory free-space directory reconstructed at open and resolves record IDs, including relocated records. |
| Future buffer pool | Will sit between the heap and disk I/O with guarded, pinned page frames and replacement policies. |
| Future relational and distributed layers | Will build on the single-node engine as defined in the roadmap. |

The storage engine uses fixed 4096-byte pages, write-through page I/O, and explicit synchronization. Full-page checksums detect invalid data on read. Recovery of damaged pages requires a valid copy. Heap updates that outgrow their page leave an address in the original slot and move bytes into an internal slot on another page. The heap validates the address graph on open. Operations touching multiple pages have no crash-atomicity guarantee. A file that reports an I/O error during mutation should be closed and inspected before further writes.

The API supports a single heap per file and sequential access through one owning instance. Callers synchronize before relying on persistence. An exclusive advisory lock prevents a second cooperating process from opening the same file. The operating system releases the lock when the file descriptor closes. Raw disk pages can be freed and reused by the disk manager. The heap retains its pages and does not reuse slot IDs, so a deleted record ID cannot refer to a later insertion.

## Roadmap

| Area | Implementation | Verification gate |
| --- | --- | --- |
| Storage engine | POSIX disk I/O, page format, slotted pages, record codec, heap and CI | CRUD across page boundaries, exact record IDs across reopen, and rejection of corrupted files |
| Buffer pool and indexing | Buffer pool, RAII guards, LRU and CLOCK, persistent B+ Tree | Reopen index and compare randomized operations with a reference container |
| SQL execution | Catalog, SQL parser, planner, execution and EXPLAIN | Execute supported SQL against the custom heap and validate results |
| Transactions and recovery | Transactions, locking, deadlock handling, WAL and checkpoints | Process crash tests and documented isolation guarantees |
| Server and clients | TCP server, CLI, Python SDK, authentication, gateway and telemetry | End-to-end client workflows and safe frame validation |
| Replication | Replication, quorum commits, elections and failover | Three-node failure and partition tests |
| Studio | Studio and live engine visualizations | Browser workflows backed by the engine |
| Performance and packaging | Profiling, reproducible benchmarks, packaging and portfolio release | Reproducible results, release documentation and demonstration |

## Development standards

Use C++20 without compiler extensions. Build with warnings enabled on Apple Clang, Clang or GCC. Use four spaces and explicit fixed-width fields in the disk format. Run CTest for each storage change and use an AddressSanitizer and UndefinedBehaviorSanitizer build for local verification. Linux and macOS CI should run from clean build directories.
