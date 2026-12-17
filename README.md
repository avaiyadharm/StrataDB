# <img src="studio/static/strata.svg" width="36" alt=""> StrataDB

**A C++20 relational database with a live view into query execution, storage and recovery.**

[![Storage](https://github.com/avaiyadharm/StrataDB/actions/workflows/storage.yml/badge.svg)](https://github.com/avaiyadharm/StrataDB/actions/workflows/storage.yml)

[![Runtime](https://github.com/avaiyadharm/StrataDB/actions/workflows/runtime.yml/badge.svg)](https://github.com/avaiyadharm/StrataDB/actions/workflows/runtime.yml)

Run a SQL query, follow its execution plan and inspect the B+ Tree pages behind it. StrataDB pairs a C++20 relational engine with a read-only browser workspace and a three-process local Raft experiment.

[Studio walkthrough](docs/STUDIO.md) · [Local HTTPS deployment](docs/LOCAL_DEPLOYMENT.md) · [Snapshot recovery](docs/RAFT_SNAPSHOTS.md) · [Verification and limitations](docs/RELEASE_CHECKLIST.md)

![Studio showing results from the warehouse database](docs/screenshots/warehouse.jpg)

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

StrataDB implements persistent 4 KiB slotted pages, integer B+ Trees, cost-based SQL planning, physical redo recovery and snapshot-assisted Raft replication. The standalone server supports concurrent readers and one writer. The separate fixed three-member cluster supports a narrower SQL subset and durable retry receipts.

[Four-minute demonstration](docs/DEMONSTRATION.md) · [Benchmark results](docs/PORTFOLIO_BENCHMARKS.md) · [Engineering report](docs/FINAL_ENGINEERING_REPORT.md)

## Run the warehouse demo

Use Make, CMake 3.24 or later, a C++20 compiler and Python 3.10+ on macOS or Linux. From the repository root run `make demo`. This builds Release binaries in `build-release`, seeds 2,048 inventory rows and four categories, collects statistics and checks a rollback. Open [Studio](http://127.0.0.1:7410). Use `make demo PORT=0` to request a free port and follow the printed URL instead.

Choose **Warehouse totals** and run it with Ctrl+Enter. **Explain analyze** shows how the join feeds four category totals. Open Catalog, select inventory and click the primary index to follow a branch into a leaf. Ctrl+C stops the demo and discards its temporary data.

```sql
SELECT id, item, quantity FROM inventory WHERE id = 102
```

The monitor still has 17 units after the rollback. See [the live inspection gallery](docs/DEMONSTRATION.md) for the separate crash recovery and replica fixtures.

![Execution steps and measured row counts](docs/screenshots/plan.jpg)

## Build and test

```sh
make test
make dataset
make debug
make sanitize
make tsan
```

The last command runs the targeted session and scheduler checks. For the smaller inventory example and the editor build directory use the following commands.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure --no-tests=error
python3 studio/demo.py --server build/stratadb_server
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

For a new standalone server on port 8818, run the following with the [Python SDK](sdk/python/README.md) installed.

```python
from stratadb import connect

with connect(port=8818) as db:
    db.execute("CREATE TABLE parts (id BIGINT PRIMARY KEY, name VARCHAR(64))")
    db.execute("INSERT INTO parts VALUES (?, ?)", (7, "Lens"))
    print(db.query("SELECT name FROM parts WHERE id = ?", (7,)))
    index = db.execute("SHOW INDEXES FROM parts").rows[0][0]
    print(db.inspect("tree", index=index))
    print(db.inspect("frames", limit=4))
```

## Verification and benchmarks

At `f444a1f`, [Storage](https://github.com/avaiyadharm/StrataDB/actions/runs/50020459207) passed 53/53 tests on both macOS and Ubuntu with sanitizers on and off. [Runtime](https://github.com/avaiyadharm/StrataDB/actions/runs/50020459047) passed both integration and container jobs. The [engineering report](docs/FINAL_ENGINEERING_REPORT.md) separates those results from local checks.

Run `make benchmark` for three Release trials. Use `make https` to check authenticated startup and persistence on the host. See [deployment prerequisites](docs/LOCAL_DEPLOYMENT.md) before running `make docker`.

## Measurements and scope

The local Release benchmark returned the same five rows in 57.82 µs with an index range and 3,631.57 µs with a forced scan. Those are medians of three 101-query trials on 6,000 rows. The [full evaluation](docs/PORTFOLIO_BENCHMARKS.md) includes memory, latency, replication, runtime overhead and raw evidence.

This is an experimental local system. The optional authenticated HTTPS gateway protects Studio. Native TCP and UDP endpoints require a trusted environment. There is no public multi-host deployment, dynamic membership or concurrent writing. The live Studio walkthrough ran in Chrome. Hosted Ubuntu ran both automated browser scripts and the standalone and replicated Docker checks. Local macOS Docker access and isolated Chrome launch remain restricted. See the [checklist](docs/RELEASE_CHECKLIST.md) for the exact tested configurations.


## How a write reaches disk

- **Storage.** A record ID identifies a page and slot. A B+ Tree maps integer keys to records. RAII guards pin and latch frames in a shared LRU or CLOCK buffer pool. Raw storage users call `sync()` explicitly.
- **Transactions.** Readers share admission. One writer works on private page changes. Commit publishes physical redo before applying database pages. Recovery can replay the same images safely after interruption.
- **Replication.** A separate fixed three-member Raft experiment commits a supported SQL batch with its retry receipt. Compaction retains a snapshot boundary. A lagging follower verifies the transferred image, installs a new database generation and applies the remaining log.

## Engineering references

- [Architecture and verification](ARCHITECTURE.md)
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

![Local replica roles and snapshot progress](docs/screenshots/replicas.jpg)

Use the [local Studio walkthrough](docs/STUDIO.md) to browse real SQL results, inspect execution plans and catalog data, and check configured replica nodes. The [Python SDK](sdk/python/README.md) supports both standalone connections and the separate [replica client protocol](docs/REPLICA_CLIENT_PROTOCOL.md).

[Clustered SQL and durable batches](docs/DISTRIBUTED_SQL.md) · [Persistent cluster identity](docs/CLUSTER_IDENTITY.md)

[Create and verify a local Raft snapshot](docs/RAFT_SNAPSHOTS.md)
