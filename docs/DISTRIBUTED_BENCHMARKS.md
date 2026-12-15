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
