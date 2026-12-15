# Replication engineering report

## Starting point

The local `main` checkout was clean at `49164990931045a4a752d9668b371e0996740959`, matching the local `origin/main` reference. The GitHub Actions run for that commit completed successfully on both Ubuntu and macOS, with and without sanitizers. Those hosted results cover the starting commit. The work described here was tested locally and has not been pushed.

Reviewed CMake and CTest registration, the existing SQL server and session scheduler, logical database writes, catalog loading, physical redo publication and recovery, and the existing benchmarks. Clean baseline builds used the locally available pinned GoogleTest source. The repository's fetch URL and checksum were preserved.

| Build or comparison | Baseline | With replication |
| --- | ---: | ---: |
| Debug CTest | 32/32 | 40/40 |
| Release CTest | 32/32 | 40/40 |
| ASan and UBSan CTest | 32/32 | 40/40 |
| Targeted TSan CTest | | 12/12 |
| SQLite differential statements | 66 | 66 |

The targeted TSan run included the eight new tests and the existing session ownership, admission, streaming, and TCP integration cases. The new CTest groups cover voting and term checks, partitions and old-leader conflicts, seeded reordering and loss, interrupted persistence, invalid peer frames, database convergence, application recovery, and three independent processes.

## Reproduce

```sh
cmake -S . -B build-replicas -DCMAKE_BUILD_TYPE=Debug -DSTRATADB_FETCH_GTEST=ON
cmake --build build-replicas --parallel
ctest --test-dir build-replicas --output-on-failure --no-tests=error
```

The same commands ran in separate Release and sanitizer builds. The sanitizer build used `-DSTRATADB_SANITIZERS=ON` and CTest with `UBSAN_OPTIONS=halt_on_error=1`. The TSan build used `-DCMAKE_CXX_FLAGS=-fsanitize=thread` and `-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread`, with the following subset:

```sh
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-session-tsan --output-on-failure \
  -R 'raft\.|replication\.|sessions\.(ownership|admission|streaming)|network\.integration'
```

## Main implementation

- `engine/src/raft_node.cpp` implements the independently testable Raft state machine.
- `engine/src/raft_file_storage.cpp` implements synchronized state publication and verifies format, membership, bounds, and checksum on reload.
- `engine/src/raft_rpc.cpp` implements the independent bounded peer format.
- `engine/src/raft_database_machine.cpp` applies typed operations and advances a transactionally protected marker in `engine/src/database.cpp`.
- `examples/replica.cpp` runs three replicas as separate processes with loopback peer messages and a local operator interface.
- `tests/raft_tests.cpp`, `tests/replication_tests.cpp`, and `tests/replica_processes.py` exercise the independent consensus, transactional application, and running processes respectively.

The fault-injection test stops the application process before WAL write, before publication, after publication, before checkpoint pages, after the data sync, and after commit but before any external acknowledgment. Recovery restores the row and applied marker together. Re-delivery after reopen produces exactly one tested INSERT effect. The independent consensus test covers replacement of a conflicting, uncommitted suffix and verifies that earlier-term entries require a current-term majority barrier to advance commit. The subprocess experiment kills the elected leader, commits through the remaining majority, restarts the original leader, and confirms equal logical rows. It then leaves one running leader and verifies its pending entry remains unapplied.

## Measurements

The durable standalone path reached 725.3 writes/s, and the three-process loopback run reached 68.2–69.1 writes/s across three trials. Median replicated acknowledgment was 14.44–14.54 ms and leader failover was observed in 236–303 ms. See [benchmark method and raw data](DISTRIBUTED_BENCHMARKS.md).

## Remaining scope

The replica interface is limited to the typed fixed-schema operations. Clustered SQL and SDK integration, quorum reads, persisted client-request deduplication, snapshots and log compaction, and multi-host authentication and encryption remain open. The Docker CLI was present, but its daemon socket was unavailable. The verified deployment uses three native processes on one machine. See [the local experiment](CLUSTER_DEPLOYMENT.md), [consensus details](RAFT_CONSENSUS.md), and [acknowledgment and read guarantees](DISTRIBUTED_ARCHITECTURE.md).

This report records the original native-replication implementation. For the subsequent structured replica client, quorum read and Studio verification, see [Studio engineering report](STUDIO_ENGINEERING_REPORT.md).
