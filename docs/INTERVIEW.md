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
