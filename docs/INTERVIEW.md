# Explaining StrataDB

## 30-second introduction

I built a C++20 relational database from disk pages through SQL execution and local replication. The most interesting failure case was a client losing its reply after a commit. The replicated batch stores a receipt with the data and applied index, so a retry using the same identity can recover the result. A snapshot has to preserve that receipt too.

| Topic and implementation | Explanation and trade-off |
| --- | --- |
| Slotted heap in page.cpp and heap_file.cpp | A record ID names a page and slot. Moving payload bytes keeps the slot stable. A growing row can forward to an internal slot on another page, costing a second access. Deleted slots are never reassigned. |
| Index in b_plus_tree.cpp | An anchor identifies the root. Internal separators route searches. Leaf links serve ordered scans. With fanout B, a lookup visits O(log_B N) pages and a range continues across the matching leaves. Splits and merges cost writes. |
| Buffer ownership in buffer_pool.cpp | An RAII guard pins and latches a frame until destruction. LRU maintains recency. CLOCK clears reference bits to give pages a second chance. Both may inspect O(F) frames when many are pinned. |
| SQL in sql.cpp and plan.cpp | ANALYZE informs cardinality and cost estimates. Index bounds narrow candidates, then residual filters preserve semantics. Hash joins trade memory for expected O(n + m + output) work. Nested loops can compare O(nm) pairs. Skew and stale statistics can change the best plan. |
| Session scheduling in session.cpp | FIFO admission allows overlapping readers and one exclusive writer. A waiting writer holds back later readers. This simplifies isolation but makes a long transaction visible as queue delay. |
| Recovery in redo_log.cpp | Private overlays prevent uncommitted writes from reaching the database. Commit publishes physical redo, applies and forces pages and retires the file. Replaying page images is idempotent. The cost is synchronous I/O. |
| Protocol in protocol.cpp and SDK | Length-delimited TCP frames carry request IDs and typed parameters. A stream can fail after returning some rows. The SDK closes abandoned streams to preserve framing. |
| Consensus in raft_node.cpp and replica.cpp | Terms, persisted votes and majority replication protect commitment. A lost reply has an unknown outcome. The caller reuses the same client ID, sequence and batch. A stale or conflicting request must not silently become a new mutation. |
| Snapshot recovery in raft_snapshot.cpp | Compaction bounds retained history at an applied boundary. A lagging peer acknowledges chunks, verifies the image, rebinds its identity and publishes the selected generation with the suffix. Capture and installation cost O(database bytes). |
| Studio in server.cpp, studio/server.py and studio/static | The browser uses read-only HTTP routes over the SDK. Bounded native inspection reports actual page, index, frame and session metadata. The gateway supports HTTPS and Basic authentication. Peer communication trusts the local namespace. |

## Resume entry

**StrataDB | C++20, Python, SQL, Raft, CMake, GitHub Actions**

- Built a C++20 relational engine with persistent slotted pages, B+ Trees, RAII buffer guards, LRU and CLOCK replacement.
- Implemented cost-based SQL execution, concurrent readers and single-writer redo recovery. Indexed access cut median range latency from 3,833.62 to 68.11 µs on 6,000 rows.
- Developed three-member Raft replication with durable retries and snapshot recovery. Verified 53 tests per hosted storage configuration and measured 4.07× row throughput with four-row batches on loopback.

### Short version

- Built a C++20 database with B+ Trees, page caching, cost-based SQL and physical redo recovery. Indexed range queries took 68 µs versus 3,834 µs for scans on 6,000 rows.
- Implemented three-node Raft replication, retry deduplication and snapshot recovery. Passed 53 tests per macOS and Ubuntu storage configuration.

[Measurement context](PORTFOLIO_BENCHMARKS.md#source-archive-recheck-at-f444a1f) · [Verification](FINAL_ENGINEERING_REPORT.md)

## Repository description

C++20 relational database with persistent B+ Trees, cost-based SQL plans, physical redo recovery, a local Raft replication experiment and a browser for inspecting live engine state.

## Two-minute architecture explanation

I wanted to follow a query from SQL down to a page on disk and explain what happens if the process stops halfway through a write. I built the storage layer around 4 KiB pages. Records have stable slot identifiers, so an index can refer to a record even when its bytes move inside a page. A shared buffer pool keeps hot pages in memory. A guard pins a frame for the duration of an access and releases it when the guard goes out of scope.

The planner uses statistics to choose an access path. For example, in one warehouse query the primary key bounds identify five consecutive products. In a separate 6,000-row benchmark, an index range visited 21 candidates. A residual filter left five matches. A forced scan checked all 6,000 and returned the same rows. Studio lets me inspect those plan decisions and the actual index pages.

For transactions I chose shared readers and a single exclusive writer. The writer keeps changes private until commit. The engine publishes redo before applying database pages. If the process crashes after publication, startup can restore the committed page images. The cost of this design is that a long transaction can delay other sessions.

Replication runs in a separate three-process experiment. A particularly useful test is losing the reply to a committed write. A client can retry the same batch because its receipt is part of the replicated state. A follower that falls too far behind can install a verified snapshot, recover the receipt and catch up on later log entries. I test this with process exits and packet loss on loopback. Multi-host security and dynamic membership are outside the experiment.

## Questions to rehearse

Paths below are relative to `engine/src` unless they start with `tests/` or `examples/`.

### Storage and execution

**Why use pages?** `disk_manager.cpp` reads and writes fixed-size units. The same 4 KiB unit can be identified by page number, cached in one frame and restored from a redo image. Small records share a page.

**How do variable-length records fit?** `Page` in `page.cpp` keeps slot metadata separate from payload bytes. Compaction changes offsets while preserving the page and slot identifier. `HeapFile` in `heap_file.cpp` can forward a growing row at the cost of another access.

**How does memory stay bounded?** `BufferPool` in `buffer_pool.cpp` maps resident pages to a limited set of frames. A miss needs a free or eligible frame. Dirty contents must be preserved before reuse. An engine miss may still hit the OS cache.

**Why pin and latch separately?** The guards in `buffer_pool.cpp` prevent eviction while a caller holds a page and coordinate access to its contents. LRU tracks recency. CLOCK gives referenced frames another chance. Neither can evict a pinned frame.

**What happens during insertion?** In `b_plus_tree.cpp`, `BPlusTree::leaf_for` routes searches by separators. `insert_into` descends recursively and propagates a new sibling up when a node overflows. Leaf links preserve scan order. A root split requires a new root.

**When is a scan cheaper?** In `sql.cpp`, a selective index range cuts candidate reads. With broad bounds the cost of visiting scattered heap records can dominate. In the 6,000-row example, residual filtering reduced 21 candidates to five answers. `plan.cpp` exposes the measured work.

**Why choose a hash join?** The executor in `sql.cpp` can build a hash table for equality matches and probe it instead of comparing every pair. Nested loops avoid that build cost and can be sensible with small inputs. Explain the trade-off using the separate 12,000-row comparison.

**Can estimates be wrong?** Yes. Statistics gathered by ANALYZE can become stale or miss skew. Compare estimated access rows and cost in `plan.cpp` with the actual candidate and output counts from EXPLAIN ANALYZE.

### Transactions and operating systems

**What limits concurrency?** `Session` and `SessionScheduler` in `session.cpp` and `session_scheduler.hpp` admit overlapping readers or one exclusive writer. New readers queue behind a waiting writer. Long transactions therefore affect queue latency.

**Where is the write-ahead boundary?** `database.cpp` holds changes privately, then publishes physical redo via `redo_log.cpp` before applying pages. Filesystem synchronization matters because buffered writes can return before storage is durable.

**Why is replay idempotent?** `redo_log.cpp` restores the same committed images at the same locations. Repeating an image does not increment a counter twice. The inspection.replay test reopens again to check that completed recovery retires the redo.

### Replication and failure testing

**How does an election work?** `Node` in `raft_node.cpp` advances its term and requests votes. A candidate needs two votes in the fixed three-member configuration. Persisted term and vote state prevent a restart from granting another vote in the same term.

**When does an entry commit?** The leader in `raft_node.cpp` tracks follower progress and checks the majority position against its current term before advancing commitment. A follower limits commitment to matched entries. Applying a committed command to the database is a separate step.

**How does an offline follower catch up?** When the needed prefix has been compacted, the leader supplies a snapshot. `raft_snapshot.cpp` and `examples/replica.cpp` handle the verified generation and transfer. The follower resumes at the included boundary and replays the remaining suffix.

**What if a reply is lost?** `DatabaseMachine` in `raft_database_machine.cpp` retains a receipt with the applied state. Retry the same client identity, sequence and batch. A new identity could be interpreted as a new command.

**How do you test distributed failures?** `tests/raft_tests.cpp` exercises controlled schedules. `tests/snapshot_install.py` interrupts transfers and publication, restarts processes and checks recovery. Packet loss and process termination do not reproduce every hardware fault.

### Engineering decisions

**What do sanitizers prove?** The CMake sanitizer configuration instruments exercised paths for memory and undefined-behavior errors. `make tsan` targets ownership, admission and scheduler inspection. A passing run does not prove race freedom for every schedule.

**What did simplicity cost?** The scheduler and private page changes in `session.cpp` and `database.cpp` make rollback and recovery easier to reason about. They also serialize writers and let slow readers delay updates.

**How does this differ from a mature database?** The SQL subset in `sql.cpp`, the single-writer scheduler and the fixed membership in `raft_node.cpp` limit workload coverage. Studio protects its gateway. Native protocols assume trusted peers. The local benchmark supplies no cross-product comparison.

**What would you investigate with six more months?** I would instrument `protocol.cpp` and the SDK around request serialization, server execution and decoding. I would alternate builds under controlled load to explain the observed lookup latency spread, then extend failure schedules in `tests/raft_tests.cpp`. These are proposals.
