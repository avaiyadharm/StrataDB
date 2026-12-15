# Optimizer and local TCP verification

The relational engine persists statistics through the catalog and existing redo path. The query planner uses integer bounds and sampled selectivity to choose between available B+ Tree paths and the heap scan. The execution path uses the same bound expressions for residual filtering, and the TCP server uses the existing session scheduler and exclusive writer admission. See [query execution](QUERY_EXECUTION.md) and the [network protocol](NETWORK_PROTOCOL.md).

## Verification

The pre-change Release checkout passed all 29 CTest cases. The updated suite includes persisted-statistics and rollback checks, 80 deterministic comparisons of optimized and forced-scan results, multiway join and aggregate checks, a query-wide memory budget regression, and a subprocess test for the TCP server. The SQLite oracle checks 66 SQL statements. The TCP test uses the Python client, the remote CLI, and raw split and adjacent frames. It covers typed values, plans, streaming, malformed frames, telemetry, writer disconnect, and graceful shutdown with an open transaction.

| Local macOS x86-64 build | Result |
| --- | --- |
| Debug with GoogleTest | 32/32 passed |
| Release with GoogleTest | 32/32 passed |
| AddressSanitizer and UndefinedBehaviorSanitizer | 32/32 passed |
| Targeted ThreadSanitizer | 4/4 passed |

The targeted ThreadSanitizer run covered session ownership, admission, streaming, and TCP integration. Its first pass identified two workers writing diagnostics concurrently. Worker diagnostics now take the worker mutex, and the rerun passed.

## Reproduce the benchmarks

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DSTRATADB_BUILD_BENCHMARKS=ON
cmake --build build-release --parallel
test_dir=$(mktemp -d)
./build-release/optimizer_bench "$test_dir/query.sdb"
python3 benchmarks/network_bench.py ./build-release/stratadb_server
```

The optimizer benchmark loads 6,000 rows, runs ANALYZE and compares 101 executions per path in the same process. Each execution checks the result against the forced scan. It also checks that a broad predicate selects a heap scan. The network benchmark runs a real daemon over loopback. Each of its three trials measures 200 bound point lookups and 30 streams of 1,000 rows. Lookups validate their payloads and streams validate the row count and checksum. The results apply to these fixtures and the local environment.

| Workload | Candidates or returned rows | Median latency | p95 across trials |
| --- | ---: | ---: | ---: |
| Cost-based index range | 21 candidates, 5 returned | 45.40 µs | |
| Forced heap scan | 6,000 candidates, 5 returned | 2,656.85 µs | |
| Loopback typed lookup | 1 returned | 97.99–216.03 µs | 133.83–328.93 µs |
| Loopback stream | 1,000 returned | 12.74–14.02 ms | 13.38–21.25 ms |

These measurements used AppleClang 21.0.0, macOS 26.6.2 on x86-64, a Release build, and Python 3.13.2. The selective index plan ran about 59 times faster than the forced scan on this fixture. The network ranges show the minimum and maximum per-trial statistics, and include client decoding and loopback round trips.

Raw timing data is in [optimizer.csv](../benchmarks/results/optimizer-network/optimizer.csv) and [network.csv](../benchmarks/results/optimizer-network/network.csv).
