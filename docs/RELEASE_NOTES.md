# StrataDB — Persistent SQL storage, recovery and live inspection

Draft for an optional GitHub release. The verified source is [9decb52](https://github.com/avaiyadharm/StrataDB/commit/9decb52140798fa5b27d5646348def42840320fd).

StrataDB is a C++20 relational database that exposes the work behind a SQL statement. Run `make demo` and open the printed address to explore a disposable warehouse in the read-only Studio interface.

## Highlights

- Persistent 4 KiB slotted pages and integer B+ Trees share a buffer pool with RAII guards, LRU and CLOCK replacement.
- Statistics inform query planning. Structured execution plans expose index bounds, scans, joins and measured row counts.
- Concurrent read sessions share access. A single writer commits through physical redo, with crash recovery on reopen.
- A separate fixed three-member Raft experiment supports replicated SQL batches, durable retry receipts, compaction and snapshot installation for lagging followers.
- The Python SDK supports typed parameters, streamed results and engine inspection. Studio exposes plan, page, frame, transaction, recovery and replica views.
- An optional authenticated HTTPS gateway and Docker Compose setup support local deployment.

## Evidence

[Storage](https://github.com/avaiyadharm/StrataDB/actions/runs/50033686041) passed 53/53 tests in each of four configurations. [Runtime](https://github.com/avaiyadharm/StrataDB/actions/runs/50033686051) passed browser, SDK and container checks. The [benchmark report](https://github.com/avaiyadharm/StrataDB/blob/9decb52/docs/PORTFOLIO_BENCHMARKS.md) includes workloads, raw evidence and measurement limits. The earlier 60-row loopback recheck measured 27.01 rows/s individually and 109.92 rows/s in batches of four.

## Limitations

The standalone database and replica cluster store separate data. Replicated SQL is a subset. Native endpoints require a trusted environment. Interactive browser authentication with a locally trusted certificate still needs confirmation. Concurrent writers, MVCC, sharding, dynamic cluster membership and general multi-host production deployment are outside this release.
