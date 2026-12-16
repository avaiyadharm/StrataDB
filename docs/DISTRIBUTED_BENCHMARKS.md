# Replicated write benchmarks

Release results from macOS 26.6.2 on x86-64 with AppleClang 21.0.0 and Python 3.13.2. The managed environment did not expose the hardware model. Each workload issues 100 sequential autocommit inserts of a BIGINT key and short string. The standalone run uses the local relational API. The in-process replication run uses three independent durable Raft and relational files with controlled delivery. The process run uses three separate loopback processes, the operator pipe for requests, and the actual peer socket path. The replica acknowledges after quorum replication and durable local application.

| Workload | p50 | p95 | p99 | Writes/s |
| --- | ---: | ---: | ---: | ---: |
| Standalone durable | 1.38 ms | 1.53 ms | 1.56 ms | 725.3 |
| Three replicas in one process | 6.20 ms | 6.65 ms | 7.44 ms | 159.8 |
| Three replica processes, range across three trials | 14.44–14.54 ms | 15.62–15.92 ms | 16.07–16.89 ms | 68.2–69.1 |

The three native process trials took **262–333 ms** from startup to observed leader election, **236–303 ms** from killing the leader to observing its replacement, and **817–853 ms** from restarting the old leader to observing application of the new update on all replicas. The leadership figures include polling and process overhead. The restarted replica had a small suffix to reconcile. The leader state image measured **6,617 bytes** after this sample workload. The harness checks all 100 logical row values after recovery.

These workloads use one operation at a time on one host. The differences include coordination and durability work as well as different execution and measurement paths. They do not characterize general throughput, WAN behavior, isolated fsync latency, memory consumption, or large-log growth.

```sh
./build-raft-baseline-release/tests/stratadb_replication_tests benchmark
python3 benchmarks/replica_bench.py ./build-raft-baseline-release/stratadb_replica
```

Raw results are in [durability.csv](../benchmarks/results/replication/durability.csv) and [processes.csv](../benchmarks/results/replication/processes.csv). Existing benchmark files were preserved.

## Raft state image scaling

On the same compiler and macOS architecture, the Release `raft_storage_bench` benchmark added one 64-byte entry at a time to a disposable state image. It measured 15 save and reload cycles at each starting size, checking the full state after every reload. Save latency covers serialization, checksum, write, file synchronization, rename, and directory synchronization. Reload is an immediate local read and decode and may benefit from the OS cache.

| Starting entries | Final image size | Median save | Median reload |
| ---: | ---: | ---: | ---: |
| 100 | 9,827 B | 0.87 ms | 0.13 ms |
| 1,000 | 86,327 B | 1.01 ms | 0.35 ms |
| 5,000 | 426,327 B | 2.08 ms | 1.26 ms |

Each save rewrites the entire image. A quorum read also appends a barrier entry. This adds sustained storage overhead even on a read-heavy replica and gives a reason to evaluate compaction before wider deployment. The test does not isolate sync latency or measure process startup.

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DSTRATADB_BUILD_BENCHMARKS=ON
cmake --build build-release --target raft_storage_bench
./build-release/raft_storage_bench
```

[Raw state image measurements](../benchmarks/results/replication/state_image_scale.csv)

## Replicated SQL batches

A local Release run on macOS x86-64 with Apple Clang 21 and Python 3.13 used three native replicas with independent durable data files and a shared cluster UUID. Each workload inserted the same 60 sequential BIGINT keys and short strings. Each acknowledgment waited for majority commitment and local durable application. The benchmark confirmed identical final rows on all three replicas with bounded SQL reads.

| Rows per request | Requests | Request median | Throughput |
| ---: | ---: | ---: | ---: |
| 1 | 60 | 37.440 ms | 25.945 rows/s |
| 4 | 15 | 37.626 ms | 105.358 rows/s |

The roughly 4.1× throughput difference is for this short loopback run. A four-row request amortizes consensus and durability work across four mutations. The table compares per-request latency and row throughput separately. It provides no cross-host or peak-memory estimate, and 15 batched requests do not justify a tail-latency claim.

```sh
python3 benchmarks/replicated_sql_bench.py ./build-release/stratadb_replica
```

[Raw SQL batch measurements](../benchmarks/results/replication/sql_batches.csv)
