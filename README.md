# <img src="studio/static/strata.svg" width="36" alt=""> StrataDB

**Database engineering from first principles.**

Run a SQL query, follow its execution plan and inspect the B+ Tree pages behind it. StrataDB pairs a C++20 relational engine with a read-only browser workspace and a three-process local Raft experiment.

[Studio walkthrough](docs/STUDIO.md) · [Local HTTPS deployment](docs/LOCAL_DEPLOYMENT.md) · [Snapshot recovery](docs/RAFT_SNAPSHOTS.md) · [Verification and limitations](docs/RELEASE_CHECKLIST.md)

```mermaid
flowchart TD
    Studio[StrataDB Studio] --> Gateway[Read-only Python gateway]
    Gateway --> SDK[Python SDK]
    SDK --> SQL[Standalone SQL server]
    SQL --> Planner[Planner and executor]
    Planner --> Storage[Heap, indexes and buffer pool]
    Storage --> Redo[Database and physical redo]
    SDK --> Cluster[Local Raft cluster]
    Cluster --> Member[Per-member database, log and snapshots]
```

StrataDB is a C++20 database engine project. Its storage engine implements a persistent heap with variable-length records, stable record IDs, a typed record codec, and fixed-size pages.

## Build and test

Use CMake 3.24 or later and a C++20 compiler on macOS or Linux.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The storage, buffer, and index tests run directly through CTest on a clean machine. When GoogleTest is installed, CMake registers the same cases with GoogleTest. Pass `-DSTRATADB_FETCH_GTEST=ON` to download the pinned GoogleTest release, as CI does. Pass `-DSTRATADB_SANITIZERS=ON` in a separate build directory to enable AddressSanitizer and UndefinedBehaviorSanitizer.

Open the repository root in Antigravity and configure CMake using the commands above. With Unix Makefiles or Ninja, CMake writes `build/compile_commands.json`, which clangd reads through `.clangd`. Use clangd as the C++ language server and restart it after the first configure if the editor still shows stale diagnostics.

## Try the storage engine

Run each command against a new demo file. Separate invocations reopen the same database.

```sh
demo_dir=$(mktemp -d)
./build/storage_demo append "$demo_dir/people.sdb" Alice
./build/storage_demo append "$demo_dir/people.sdb" Bob
./build/storage_demo list "$demo_dir/people.sdb"
```

The first two commands print the assigned record IDs. The last command lists those IDs and names from disk. To embed the library, link the `stratadb_storage` target and use `stratadb::storage::HeapFile`.

## Embedded SQL

Use `./build/stratadb_sql school.sdb` with SQL on standard input. The relational format supports multiple tables, persistent schemas, and automatically discovered indexes. See the [SQL examples and supported syntax](docs/SQL_GRAMMAR.md) and the [relational design](docs/RELATIONAL_DESIGN.md).

## Local TCP server

Use `./build/stratadb_server school.sdb 8818` and connect with `./build/stratadb_remote 8818`. The Python client supports typed parameters and streaming rows. See the [network protocol and SDK examples](docs/NETWORK_PROTOCOL.md).

## Scope

Raw storage files support one heap and multiple persistent integer indexes. Relational files support multiple tables and a persistent catalog. The heap and indexes can share a configurable buffer pool with LRU or CLOCK replacement, an exclusive file lock, and explicit `sync()`. Embedded SQL commits through the redo log and recovers committed changes on reopen. Raw storage files retain their original explicit synchronization boundary. Sessions support shared read-only transactions and one exclusive writer. The TCP server uses the same single-writer session scheduler. An experimental three-process replica cluster runs a fixed set of logical writes over loopback. The standalone server still provides the full existing SQL interface.

- [Architecture and roadmap](ARCHITECTURE.md)
- [Storage API and verification](docs/STORAGE_ENGINE.md)
- [Binary page and record format](docs/PAGE_FORMAT.md)
- [Buffer pool and B+ Tree](docs/BUFFER_AND_INDEX.md)
- [Storage benchmarks](docs/BENCHMARKS.md)
- [Relational engineering report](docs/RELATIONAL_REPORT.md)
- [Transactions and recovery](docs/TRANSACTIONS.md)
- [Transaction engineering report](docs/TRANSACTION_REPORT.md)
- [Sessions and admission](docs/SESSIONS.md)
- [Query execution](docs/QUERY_EXECUTION.md)
- [Session and query engineering report](docs/SESSION_QUERY_REPORT.md)
- [Optimizer and local TCP verification](docs/OPTIMIZER_NETWORK_REPORT.md)
- [Replicated StrataDB](docs/DISTRIBUTED_ARCHITECTURE.md)
- [Run the local replica experiment](docs/CLUSTER_DEPLOYMENT.md)
- [Replication engineering report](docs/DISTRIBUTED_REPORT.md)

## StrataDB Studio

Use the [local Studio walkthrough](docs/STUDIO.md) to browse real SQL results, inspect execution plans and catalog data, and check configured replica nodes. The [Python SDK](sdk/python/README.md) supports both standalone connections and the separate [replica client protocol](docs/REPLICA_CLIENT_PROTOCOL.md).

[Clustered SQL and durable batches](docs/DISTRIBUTED_SQL.md) · [Persistent cluster identity](docs/CLUSTER_IDENTITY.md)

[Create and verify a local Raft snapshot](docs/RAFT_SNAPSHOTS.md)
