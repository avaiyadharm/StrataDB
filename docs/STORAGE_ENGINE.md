# Storage engine

`HeapFile` creates a missing file or opens and validates an existing one. It rebuilds a free-space directory and checks that each internal relocation slot has exactly one forwarding owner. Inserts use the first page with sufficient capacity and allocate a page when necessary.

| Operation | Result |
| --- | --- |
| `insert(payload)` | Returns the new record ID. Accepts 0 to 4048 bytes. |
| `get(id)` | Returns a copy of the record or an empty optional for an absent ID. |
| `update(id, payload)` | Returns whether the record was found. Growing records can move to another page while retaining the original ID. |
| `erase(id)` | Returns whether a record was removed. Compaction makes its payload space reusable. |
| `for_each(visitor)` | Streams one record at a time in ascending record ID order. Returning false stops the scan. |
| `scan()` | Returns a materialized snapshot in ascending home page and slot order. Each live record appears once. |
| `sync()` | Synchronizes the database file using POSIX `fsync`. |

`encode_record` and `decode_record` can translate typed fields to and from the opaque bytes accepted by the heap. `DiskManager` is a lower-level API for page allocation, bounds checking, free-page reuse, and complete positional I/O. A page read from the disk manager is a caller-owned snapshot bound to its current allocation generation. Reload the page before a write if another operation modified the same allocation. Shared callers use the buffer pool guards to coordinate access.

## Limits

The caller serializes access inside a process. Page checksums detect accidental corruption. Recovering a damaged file requires a valid copy. Multi-page relocations require a future write-ahead log for crash atomicity. If interruption leaves an incomplete relocation, reopen can reject the file. Synchronization covers the file descriptor. Parent-directory synchronization and power-loss durability are outside that guarantee. File growth can still occur under churn because deleted slot IDs remain reserved. Opening performs a full page validation pass and reconstructs heap metadata. The [benchmark report](BENCHMARKS.md) records the current performance and comparisons.

## Storage verification

| Check | Evidence |
| --- | --- |
| Page allocation and reuse | Reopen a file with a persisted free page, allocate it again, and verify another page remains intact. |
| Stable record IDs | Verify compaction and repeated cross-page relocation through the original ID. Delete the record and confirm the ID stays absent after reuse of its page. |
| Process persistence | Reopen a synchronized heap in a separate process, verify and delete a relocated record, synchronize, then reopen again in the parent. |
| File and record invariants | Reject malformed encodings, empty existing files, checksums that fail validation, and invalid relocation references. |
| Multiple page boundaries | Run 400 deterministic mixed operations against an in-memory reference map over repeated opens. |

Storage verification also exercises deterministic I/O faults, stale allocation snapshots, streaming scan termination, and randomized decoder inputs. See [buffer and index verification](BUFFER_AND_INDEX.md) for cache and index cases.
