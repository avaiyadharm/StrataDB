# Distributed correctness verification

Work started from a clean `main` at `4f18c3a93841d7bddf9a860e67970b56b679a4f4`. The [starting revision's Storage workflow](https://github.com/avaiyadharm/StrataDB/actions/runs/49597443771) passed all four Ubuntu and macOS jobs. The starting source was also built from a pristine Git archive locally.

| Local configuration | Starting revision | Updated |
| --- | ---: | ---: |
| Debug | 42/42 | 44/44 |
| Release | 42/42 | 44/44 |
| ASan and UBSan | 42/42 | 44/44 |
| Targeted ThreadSanitizer | 14/14 | 16/16 |

Local runs used macOS x86-64, Apple Clang 21, CMake 4.5.1 and Python 3.13.2. The build reused the verified GoogleTest source without changing committed fetch configuration. The full suites included the 66-statement SQLite comparison and all prior native storage, session, recovery, replica, and Studio tests.

The process test starts an incompatible peer and observes that neither isolated node can elect a leader. It then starts the intended peers, replicates a schema and indexed rows, tests durable rejection and rollback, replaces the leader, retries a retained rejection, and confirms the old leader catches up. It verifies that both a wrong consensus UUID and a foreign database paired with valid consensus files refuse startup. The crash test interrupts local application before and after redo publication, during checkpoint, and after commit. Recovery applies the batch and receipt together, and replay through another index preserves exactly the two inserted rows.

The Python SDK installed in a fresh virtual environment. The Studio gateway test checked allowlisted live replica SQL, rejection of a write, and exact full-width BIGINT output. Chrome rendered all three live roles and the quorum-confirmed SQL rows with the reported node, term, and applied index. JavaScript syntax and Python compilation checks passed. Docker verification remained unavailable because the local daemon was not running.

## Reproduction

```sh
cmake -S . -B build-debug -DCMAKE_BUILD_TYPE=Debug -DSTRATADB_FETCH_GTEST=ON
cmake --build build-debug --parallel
ctest --test-dir build-debug --output-on-failure --no-tests=error
ctest --test-dir build-debug --output-on-failure -R 'replication\.(sql|batch_recovery)'
```

Use a separate build with `-DCMAKE_BUILD_TYPE=Release` for performance and `-DSTRATADB_SANITIZERS=ON` for ASan and UBSan. The targeted TSan build used `-DCMAKE_CXX_FLAGS=-fsanitize=thread -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread` and selected Raft, replication, session ownership/admission/streaming, network, and Studio integration tests.

## Release boundaries

The verified changes include clustered SQL within a documented subset, atomic batches, bounded latest-receipt deduplication, persistent identity, and a read-only clustered SELECT path in Studio. Identified mode is opt-in for fresh replica directories. Loopback services remain experimental and unauthenticated. Snapshots and compaction, remote authenticated transport, broader physical-engine inspection, Docker deployment, and the full Studio redesign remain open. Hosted results for the new changes are pending.

[SQL and retry semantics](DISTRIBUTED_SQL.md) · [Cluster identity](CLUSTER_IDENTITY.md) · [Benchmarks](DISTRIBUTED_BENCHMARKS.md)
