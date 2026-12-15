# Studio and replica client engineering report

The clean starting revision was `abeccd1f77c96f5c9454dec51f26d8d9ec5e60cb`. Its [Storage workflow](https://github.com/avaiyadharm/StrataDB/actions/runs/49577652311) passed all four Ubuntu and macOS jobs. The changes in this report were built locally on macOS 26.6.2 x86-64 with Apple Clang 21, CMake 4.5.1, and Python 3.13.2. Docker Desktop had no active daemon. The new changes have no hosted or Linux results yet.

| Build and test configuration | Starting revision | With Studio and replica client |
| --- | ---: | ---: |
| Debug, GoogleTest enabled | 40/40 | 42/42 |
| Release, GoogleTest enabled | 40/40 | 42/42 |
| ASan and UBSan | 40/40 | 42/42 |
| Targeted TSan | 12/12 | 14/14 |

The two new cases run native processes. The replica test checks accepted fragmented frames, oversized-frame rejection, follower rejection, acknowledgment after durable application, no-change outcomes, full-width BIGINT keys, leader replacement, restart catch-up, and unavailable or unknown outcomes without quorum. The Studio test checks live tables, indexes, execution plans, row previews, network telemetry, and same-origin restrictions. Chrome also showed the six seeded inventory rows, actual EXPLAIN ANALYZE counters, and the real primary-key index. The SDK installed successfully in a fresh editable virtual environment using the locally available build tooling.

## Boundaries and trade-offs

The standalone server retains its SQL and transaction protocol. The independent replica client accepts fixed-schema typed operations over loopback. The Raft peer protocol and durable command encoding retain their existing formats. A quorum-confirmed read is a new replicated barrier, so every successful quorum read incurs a log append and durable application. A local read may be stale, and the client never silently switches modes or retries an uncertain write.

The SDK provides local and quorum reads and typed mutations. Studio is read-only and exposes actual query plans, catalog schemas and index metadata, and live replica status and progress. It does not yet have clustered SQL or replicated transaction batches, durable request deduplication, physical page and buffer visualization, recovery timeline inspection, persistent cluster UUID validation, snapshots, or compaction. The cluster remains fixed-membership and loopback-only.

See the [protocol](REPLICA_CLIENT_PROTOCOL.md), [local setup](STUDIO.md), and [Raft storage scaling results](DISTRIBUTED_BENCHMARKS.md#raft-state-image-scaling).
