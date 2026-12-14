# StrataDB

StrataDB is a C++20 database engine project. **V1 Storage Foundation** implements a persistent heap with variable-length records, stable record IDs, a typed record codec, and fixed-size pages.

## Build and test

Use CMake 3.24 or later and a C++20 compiler on macOS or Linux.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The six storage tests run directly through CTest on a clean machine. When GoogleTest is installed, CMake registers the same cases with GoogleTest. Pass `-DSTRATADB_FETCH_GTEST=ON` to download the pinned GoogleTest release, as CI does. Pass `-DSTRATADB_SANITIZERS=ON` in a separate build directory to enable AddressSanitizer and UndefinedBehaviorSanitizer.

## Try the storage engine

Run each command against a new demo file. Separate invocations reopen the same database.

```sh
demo_dir=$(mktemp -d)
./build/storage_demo append "$demo_dir/people.sdb" Alice
./build/storage_demo append "$demo_dir/people.sdb" Bob
./build/storage_demo list "$demo_dir/people.sdb"
```

The first two commands print the assigned record IDs. The last command lists those IDs and names from disk. To embed the library, link the `stratadb_storage` target and use `stratadb::storage::HeapFile`.

## Scope

V1 supports one heap per file with an exclusive file lock and explicit `sync()`. Its recovery guarantees cover normal reopen and process exit after synchronization. Crash-atomic operations, transaction recovery, SQL, networking and replication are later milestones.

- [Architecture and roadmap](ARCHITECTURE.md)
- [Storage API and verification](docs/STORAGE_ENGINE.md)
- [Binary page and record format](docs/PAGE_FORMAT.md)
