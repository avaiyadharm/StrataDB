# Transaction engineering report

## Repository and implementation

Started from `ff2538f` on `main` with a clean working tree. The transaction changes are local and uncommitted. The starting Debug and ASan/UBSan builds each passed 19 CTest cases.

- `engine/src/database.cpp` owns the serialized transaction context and whole-statement boundary. `engine/src/sql.cpp` adds transaction control and checked subtraction for updates.
- `engine/src/disk_manager.cpp` maintains the bounded overlay. `engine/src/buffer_pool.cpp` drains dirty frames at commit and discards frames at rollback. All physical page mutations share that boundary.
- `engine/src/redo_log.cpp` and `redo_log.hpp` implement the portable physical after-image log, publication, validation, replay and checkpoint.
- `tests/transaction_tests.cpp` covers SQL atomicity, thread ownership, process interruption, structural recovery, I/O failures and compatibility. `benchmarks/transaction_bench.py` measures durability costs with verified reopen results.
- [Transaction design](TRANSACTIONS.md) describes no-steal/force buffering and the ownership model. [WAL format](WAL_FORMAT.md) specifies the exact records and recovery ordering. [Page format](PAGE_FORMAT.md) documents the format-3 compatibility boundary.

The transactional API uses a fresh format-3 database or data exported from format 2. The raw storage API retains format 1. The code rejects a mismatched file before writing to it.

## Verification

| Local macOS configuration | Result |
| --- | --- |
| Debug, dependency-free CTest runner | 24/24 |
| Release, GoogleTest storage runner | 24/24 |
| Debug with AddressSanitizer and UndefinedBehaviorSanitizer | 24/24, no sanitizer findings |

The prior SQLite differential workload still passes all 43 statements. The new tests use disposable databases and terminate real processes at seven transfer failpoints around log publication and checkpoint writes. They interrupt recovery itself, reopen twice, and verify the resulting balances and indexes. A separate recovery workload covers catalog creation and deletion, cross-page heap relocation, index splitting and merging, and reclaimed pages. Failure tests exercise EINTR, short read and write handling, WAL write and sync errors, a partial database page write, foreign WAL identity, and checksum and truncation failures. The concurrency test verifies that a different thread cannot access or commit the owner's transaction, including after the owner thread exits. The build emitted the existing upstream GoogleTest character-conversion warning.

The working-tree verification used these commands. GoogleTest came from the local verified source.

```sh
cmake -S . -B build-transaction -DCMAKE_BUILD_TYPE=Debug
cmake -S . -B build-transaction-san -DCMAKE_BUILD_TYPE=Debug \
  -DSTRATADB_SANITIZERS=ON -DSTRATADB_FETCH_GTEST=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_GTest=ON \
  -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/tmp/stratadb-googletest
cmake -S . -B build-transaction-release -DCMAKE_BUILD_TYPE=Release \
  -DSTRATADB_BUILD_BENCHMARKS=ON -DSTRATADB_FETCH_GTEST=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_GTest=ON \
  -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/tmp/stratadb-googletest
for dir in build-transaction build-transaction-san build-transaction-release; do
  cmake --build "$dir" --parallel 4
  ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
    ctest --test-dir "$dir" --output-on-failure --no-tests=error --parallel 3
done
```

Remote CI remains unverified for the local changes.

## Measured performance

Three Release runs per mode used 200 SQL updates on one row, with execution timed through the shell and the final value checked in a separate process. The starting binary was built from a clean archive of `ff2538f`. All runs used the same Mac and storage settings.

| SQL workload | Median updates/s |
| --- | ---: |
| Previous engine with final shell synchronization | 12,585 |
| Durable redo autocommit | 841 |
| Durable redo in one explicit transaction | 12,689 |

The previous engine uses a different crash guarantee. The two redo modes show the cost of synchronizing and checkpointing each statement versus one batch. This comparison includes process startup and normal shell close.

The existing 5,000-record raw-storage benchmark was repeated in three alternating pairs. Heap lookup measured 171,323 versus 168,754 ops/s and median reopen measured 7.51 versus 7.59 ms. Median indexed lookup was 15.75 versus 15.73 µs. The small differences on this host do not resolve the larger variation in the previous engineering report. The experiment measured end-to-end workloads and did not attribute time to individual functions.

Raw outputs are in [transaction samples](../benchmarks/results/transaction-redo/transactions.csv), [storage timings](../benchmarks/results/transaction-redo/storage-timings.csv), and [storage counters](../benchmarks/results/transaction-redo/storage-counters.csv). Run `python3 benchmarks/transaction_bench.py PATH_TO_PREVIOUS_SHELL ./build-transaction-release/stratadb_sql` to reproduce the transaction workload.

## Remaining work

The verified mode is one transaction owner per database handle, with a bounded overlay and one checkpoint per commit. Concurrent table locks, wait queues and deadlock handling require a design that isolates overlays and protects readers from uncommitted changes. Advanced query operators, cost-based planning, and finer startup and free-space profiling remain pending.
