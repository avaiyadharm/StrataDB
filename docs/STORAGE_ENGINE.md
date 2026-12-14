# Storage engine

`HeapFile` creates a missing file or opens and validates an existing one. It rebuilds a free-space directory and checks that each internal relocation slot has exactly one forwarding owner. Inserts use the first page with sufficient capacity and allocate a page when necessary.

| Operation | Result |
| --- | --- |
| `insert(payload)` | Returns the new record ID. Accepts 0 to 4048 bytes. |
| `get(id)` | Returns a copy of the record or an empty optional for an absent ID. |
| `update(id, payload)` | Returns whether the record was found. Growing records can move to another page while retaining the original ID. |
| `erase(id)` | Returns whether a record was removed. Compaction makes its payload space reusable. |
| `scan()` | Returns a materialized snapshot in ascending home page and slot order. Each live record appears once. |
| `sync()` | Synchronizes the database file using POSIX `fsync`. |

`encode_record` and `decode_record` can translate typed fields to and from the opaque bytes accepted by the heap. `DiskManager` is a lower-level API for page allocation, bounds checking, free-page reuse, and complete positional I/O. A decoded `Page` is a caller-owned snapshot. Keep it within the lifetime of its allocation and reload it before writing if another operation has mutated the page.

## Limits

The caller serializes access inside a process. Page checksums detect accidental corruption. Recovering a damaged file requires a valid copy. Multi-page relocations require a future write-ahead log for crash atomicity. If interruption leaves an incomplete relocation, reopen can reject the file. The synchronization boundary covers the file descriptor. V1 provides no parent-directory sync or power-loss guarantee. File growth can still occur under churn because deleted slot IDs remain reserved. Opening performs a full page validation pass and reconstructs heap metadata. Benchmarking and cache optimization start in V2.

## V1 acceptance

| Check | Evidence |
| --- | --- |
| Page allocation and reuse | Reopen a file with a persisted free page, allocate it again, and verify another page remains intact. |
| Stable record IDs | Verify compaction and repeated cross-page relocation through the original ID. Delete the record and confirm the ID stays absent after reuse of its page. |
| Process persistence | Reopen a synchronized heap in a separate process, verify and delete a relocated record, synchronize, then reopen again in the parent. |
| File and record invariants | Reject malformed encodings, empty existing files, checksums that fail validation, and invalid relocation references. |
| Multiple page boundaries | Run 400 deterministic mixed operations against an in-memory reference map over repeated opens. |

All six CTest cases passed with Apple Clang 21.0.0 and CMake 4.5.1 on macOS, both in Debug and with AddressSanitizer and UndefinedBehaviorSanitizer. Independent parsing of the demo database confirmed its metadata, little-endian slot layout, typed record bytes, and page checksums. The local runner used the offline CTest path because the GoogleTest download could not resolve GitHub. The Linux CI job remains unverified locally.
