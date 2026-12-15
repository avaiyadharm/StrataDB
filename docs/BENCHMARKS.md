# Storage benchmarks

## Reproduce

```sh
cmake -S . -B build-bench -DCMAKE_BUILD_TYPE=Release -DSTRATADB_BUILD_BENCHMARKS=ON
cmake --build build-bench --parallel
for run in 1 2 3; do
    ./build-bench/storage_bench 5000 > "build-bench/run-$run.csv" 2> "build-bench/run-$run-counters.txt"
done
```

Pass `heap`, `cache`, or `index` as the second argument to isolate one workload. The executable uses fresh temporary database files for every run. Measurements used Apple Clang 21.0.0, CMake 4.5.1, macOS 26.6.2, and 16 reported logical CPUs on x86-64. OS caching was left enabled and there was no discarded warmup. CPU model and RAM queries were unavailable in the workspace. The preceding storage engine at commit `bfdd855` was built and measured before any engine edits with the same original heap workload. Streaming, cache, and index rows have no baseline counterpart.

- Heap workload uses 5,000 96-byte records, seed 1729 for point lookups and same-size updates, 250 updates to 4,000 bytes, five scans, a timed `sync()`, and five reopens. Ordinary mutation samples exclude the final sync. Both builds ended with 1,597,440 heap file bytes.
- Cache comparison uses 5,000 accesses to 256 pages with 32 frames, seed 1729, a 24-page hot set, a sequential access every fifth operation, and a write every tenth operation. Initial data is synchronized before timing. A final sync drains remaining dirty pages and contributes to the counter totals.
- Index comparison uses one heap and one B+ Tree sharing a 64-frame LRU pool, 5,000 distinct shuffled integer keys, and 128 identical lookup keys for both access paths. The indexed path resolves the matching record ID and reads the heap record. The sequential path evaluates the key on each streamed record and stops at the first match. Index construction is measured separately.
- Rates exclude setup. The report takes the median of each metric across three consecutive runs. Percentiles for five-operation rows and the single sync are descriptive. Peak RSS is a whole-process measurement and includes all workloads.

## Measured results

| Workload | Baseline ops/s | Shared pool ops/s | Baseline p50 (µs) | Shared pool p50 (µs) | Shared pool p95 (µs) | Shared pool p99 (µs) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Heap inserts | 45,168.2 | 85,803.7 | 20.2 | 10.6 | 11.4 | 37.7 |
| Heap point lookups | 71,879.6 | 129,725.0 | 12.4 | 12.8 | 13.3 | 14.2 |
| Heap same-size updates | 40,983.0 | 54,072.0 | 22.4 | 23.4 | 24.4 | 30.0 |
| Heap growing updates | 14,669.4 | 16,541.1 | 57.5 | 61.8 | 67.5 | 111.5 |
| Heap materialized scans | 100.4 | 106.3 | 9,736.5 | 9,348.3 | 9,799.8 | 9,799.8 |
| Heap streaming scans | — | 121.1 | — | 8,227.7 | 8,289.9 | 8,289.9 |
| Heap sync | 1,012.1 | 734.4 | 988.0 | 1,361.6 | 1,361.6 | 1,361.6 |
| Heap reopen | 98.8 | 104.5 | 9,815.6 | 9,594.0 | 9,637.1 | 9,637.1 |
| LRU trace | — | 239,592.0 | — | 0.2 | 21.7 | 22.3 |
| CLOCK trace | — | 211,941.0 | — | 0.3 | 21.8 | 22.8 |
| Index insertion | — | 61,006.4 | — | 6.6 | 29.2 | 177.9 |
| Indexed lookup | — | 41,992.1 | — | 22.0 | 35.1 | 45.8 |
| Sequential lookup | — | 1,474.3 | — | 685.2 | 1,275.7 | 1,354.0 |

| Policy | Hit rate | Reads | Writes | Evictions | Dirty flushes |
| --- | ---: | ---: | ---: | ---: | ---: |
| LRU | 71.52% | 1,424 | 500 | 1,392 | 500 |
| CLOCK | 67.00% | 1,650 | 500 | 1,618 | 500 |

The indexed path measured 22.0 µs at the median versus 685.2 µs for the sequential path on this workload. LRU had the higher hit rate on this trace. Heap reopen measured 9.59 ms with the shared pool and 9.82 ms in the baseline. The median peak resident memory across full runs was 8.09 MiB.

Raw timing samples and counters are in [storage-operations.csv](../benchmarks/results/storage-operations.csv) and [storage-counters.csv](../benchmarks/results/storage-counters.csv).

## Verification runs

| Build or stage | Result |
| --- | --- |
| Original Release build | 6/6 CTest cases and three baseline runs |
| Reliability with ASan and UBSan | 7/7 CTest cases and a 1,000-record smoke benchmark |
| Shared buffer pool with ASan and UBSan | 8/8 CTest cases after heap integration |
| Index and shared pool, Release | 12/12 through CTest and direct GoogleTest |
| Index and shared pool, ASan and UBSan | 12/12 through CTest and direct GoogleTest, with no sanitizer findings |
| Dependency-free Debug build | 12/12 through CTest |

The old and new demos both read a heap-only file after it was written by the other binary. Local verification used macOS. Ubuntu coverage for these changes is pending the remote workflow.

The [transaction engineering report](TRANSACTION_REPORT.md) adds paired raw-storage runs and measures durable autocommit and batch commit.
