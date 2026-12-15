# Relational engineering report

## Repository and baseline

Started from commit `9782914`. The working tree already contained a modified Finder metadata file. Baseline Debug, Release, and Debug with ASan and UBSan each passed 12 storage tests. The baseline Release binary was built before the ownership changes. This work preserves the earlier results in [the storage benchmark report](BENCHMARKS.md).

## Implementation

- `engine/src/database.cpp` and `engine/include/stratadb/relational/database.hpp` implement the embedded database, persistent catalog, schema validation, table ownership and index coordination.
- `engine/src/sql.cpp` and `engine/include/stratadb/relational/sql.hpp` implement tokenization, parsing, binding, and SQL dispatch. `examples/sql_shell.cpp` adds a runnable embedded client.
- The page, disk manager, buffer pool, and heap implementations distinguish the raw and relational formats and route table access through a persistent heap owner. The B+ Tree adds streaming traversal from a key and page reclamation for DROP.
- `tests/relational_tests.cpp` covers persistence, physical page reuse, constraints, SQL, compatibility, and corrupt indexes. `tests/sql_differential.py` uses SQLite as an oracle for equivalent statements.
- [Relational design](RELATIONAL_DESIGN.md) describes ownership, concurrency, alternatives, and the proposed recovery protocol. [Page format](PAGE_FORMAT.md) specifies the binary extension.

## Verification

| Build | Test result |
| --- | --- |
| Debug, dependency-free storage runner | 19/19 CTest |
| Release, GoogleTest storage runner | 19/19 CTest |
| Debug with ASan and UBSan, GoogleTest storage runner | 19/19 CTest, no sanitizer findings |

Each run included 43 differential SQL statements executed across independent shell processes. The standalone students workflow also returned Alice's updated value after reopen and selected the primary B+ Tree in EXPLAIN. The page-reuse test verifies that the same physical page and slot can represent a new row while the old table-scoped ID remains invalid. Corruption tests reject a structurally valid index with a wrong key, and an index absent from the catalog. During compilation, an ADL collision with `std::bind` was fixed by naming the predicate binder explicitly. The macOS test target also needed the POSIX header declaring `mkdtemp`.

The build and verification commands used on macOS were:

```sh
cmake -S . -B build-relational -DCMAKE_BUILD_TYPE=Debug
cmake -S . -B build-relational-sanitized -DCMAKE_BUILD_TYPE=Debug \
  -DSTRATADB_SANITIZERS=ON -DSTRATADB_FETCH_GTEST=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_GTest=ON \
  -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/tmp/stratadb-googletest
cmake -S . -B build-relational-release -DCMAKE_BUILD_TYPE=Release \
  -DSTRATADB_BUILD_BENCHMARKS=ON -DSTRATADB_FETCH_GTEST=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_GTest=ON \
  -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/tmp/stratadb-googletest
for dir in build-relational build-relational-sanitized build-relational-release; do
  cmake --build "$dir" --parallel 4
  ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
    ctest --test-dir "$dir" --output-on-failure --no-tests=error --parallel 3
done
```

## Performance comparison

Three alternating pairs ran the existing Release `storage_bench 5000` workload on the same Mac with Apple Clang 21 and CMake 4.5.1. Both binaries used the same seeds, cache capacities, and synchronization schedule. OS caching remained enabled. These workloads measure the lower-level storage path shared by the two builds. They exclude SQL parsing and catalog startup validation. Values summarize medians across runs. The original historical measurement files remain separate.

| Workload | Starting commit | Working tree | Change |
| --- | ---: | ---: | ---: |
| Heap insert | 105,953.00 ops/s | 101,699.00 ops/s | -4.0% |
| Heap point lookup | 153,233.00 ops/s | 123,366.00 ops/s | -19.5% |
| Same-size update p50 | 17.68 µs | 19.18 µs | +8.5% |
| File sync p50 | 1.11 ms | 1.15 ms | +3.6% |
| Heap reopen p50 | 7.93 ms | 9.61 ms | +21.2% |
| Indexed lookup p50 | 17.04 µs | 18.82 µs | +10.4% |
| Sequential lookup p50 | 503.14 µs | 590.36 µs | +17.3% |

The three per-run file-sync measurements were 0.93, 1.59, 1.11 versus 0.83, 1.15, 1.80 ms for the starting commit and working tree, respectively. Same-size update p50 samples were 18.85, 17.68, 17.28 versus 19.18, 17.74, 21.73 µs. Each sync row comes from a single timed sync per run. These samples expose run-to-run variation and are insufficient for a statistical significance claim. Heap point throughput was lower and reopen p50 was higher in all three pairs. The change adds heap-owner directory construction at open and owner checks during heap page reads. The benchmark did not profile those paths separately, and other read workloads also slowed in two pairs.

[Paired timing output](../benchmarks/results/relational-ownership/timings.csv) and [I/O counters](../benchmarks/results/relational-ownership/counters.csv) contain the per-run evidence.

## Boundaries

The [SQL capability table](SQL_GRAMMAR.md) records the supported grammar. Heap free-space selection is still linear within a table. Query output is materialized, and planning has no cost model. The local database serializes operations. Compound writes lack crash atomicity. WAL, transactions, and distributed operation remain future work. The CI configuration was preserved. This working tree was verified on macOS and has no remote CI result.
