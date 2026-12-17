# Explaining StrataDB

**Short introduction.** I built a C++20 relational database from disk pages through SQL execution and local replication. The most interesting failure case was a client losing its reply after a commit. The replicated batch stores a receipt with the data and applied index, so a retry using the same identity can recover the result. A snapshot has to preserve that receipt too.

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

```latex
\textbf{StrataDB} \hfill \href{https://github.com/avaiyadharm/StrataDB}{GitHub}\\
\textit{C++20, Python, SQL, Raft, TCP/IP, CMake, GitHub Actions}
\begin{itemize}
  \item Built a persistent relational engine with 4 KiB slotted pages, B+ Tree indexes, RAII buffer guards and cost-based SQL planning.
  \item Implemented physical redo recovery, durable request deduplication and snapshot-assisted catch-up in a three-process Raft cluster.
  \item Validated 53 local tests in Debug, Release and ASan/UBSan builds and measured 3.99$\times$ higher row throughput with four-row batches in a 60-row loopback experiment.
\end{itemize}
```

## Repository description

C++20 relational database with persistent B+ Trees, cost-based SQL plans, physical redo recovery, a local Raft replication experiment and a browser for inspecting live engine state.

## Two-minute architecture explanation

I wanted to follow a query from SQL down to a page on disk and explain what happens if the process stops halfway through a write. I built the storage layer around 4 KiB pages. Records have stable slot identifiers, so an index can refer to a record even when its bytes move inside a page. A shared buffer pool keeps hot pages in memory. A guard pins a frame for the duration of an access and releases it when the guard goes out of scope.

The planner uses statistics to choose an access path. For example, in one warehouse query the primary key bounds identify five consecutive products. In a separate 6,000-row benchmark, an index range visited 21 candidates. A residual filter left five matches. A forced scan checked all 6,000 and returned the same rows. Studio lets me inspect those plan decisions and the actual index pages.

For transactions I chose shared readers and a single exclusive writer. The writer keeps changes private until commit. The engine publishes redo before applying database pages. If the process crashes after publication, startup can restore the committed page images. The cost of this design is that a long transaction can delay other sessions.

Replication runs in a separate three-process experiment. A particularly useful test is losing the reply to a committed write. A client can retry the same batch because its receipt is part of the replicated state. A follower that falls too far behind can install a verified snapshot, recover the receipt and catch up on later log entries. I test this with process exits and packet loss on loopback. Multi-host security and dynamic membership are outside the experiment.

## Questions to rehearse

**Why store a slot number instead of a byte offset in an index?** Compaction changes physical offsets. A slot supplies indirection. Forwarded rows may require another page read.

**What makes a range scan efficient?** After descending to the first matching leaf, the cursor follows leaf links until the upper bound. Retrieving scattered heap rows can still make a broad range expensive.

**What does the OS page cache change?** A buffer miss can hit the OS cache. Engine read counters alone cannot establish physical disk I/O. A successful buffered write also does not establish durable storage.

**Why pin and latch separately?** A pin keeps the frame resident. A latch coordinates access to its contents. RAII releases both on ordinary returns and exceptions.

**How do you keep a writer from waiting behind an endless stream of new readers?** Admission queues later readers behind an already waiting writer. Existing readers still have to finish.

**What if a crash occurs after some committed pages reach disk?** Recovery reapplies published page images. Repeating the same images is safe. The replay test opens the database a second time to confirm the redo has been retired.

**What if two of three replicas become unreachable?** One member cannot form a majority for a new commit. A client that lost its response must preserve the original request identity when retrying.

**Why test retries after compaction?** The original log entry may be gone. Restoring the receipt with the database and applied position lets the new leader recognize a duplicate.

**When would you choose a nested loop?** A small input or a tight memory budget can make building a hash table unattractive. Compare actual row counts and memory costs before generalizing from a single join benchmark.
