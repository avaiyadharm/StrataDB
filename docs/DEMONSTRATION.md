# StrataDB recording guide

Aim for four minutes. Use disposable local data. Hide shell prompts containing personal paths, credentials and unrelated windows. Browser screenshots and recording are pending.

## Start from the repository root

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --parallel 4
python3 studio/demo.py --server build/stratadb_server --port 7410
```

Open http://127.0.0.1:7410 on the same machine. The script starts the native server, creates inventory and categories in a temporary database, commits the seed and rolls back a change to the monitor quantity. Ctrl+C stops this demo. Use a separate terminal for CTest.

## Recording sequence

**0:00–0:30 · Engine and catalog**  
Introduce the C++20 database and its read-only Studio. Open Catalog, inventory, then categories. Copy the inventory primary index name.

**0:30–1:25 · Query and plan**  
Run each query separately. Use Explain analyze on the SELECT text. The gateway supplies the EXPLAIN prefix.

```sql
SELECT item, quantity FROM inventory WHERE id = 2
```

Expected row — Monitor, 12. The verified demo selected an index lookup, estimated one access row and emitted one row. Click each step, then show raw JSON. A different machine can report a different elapsed time.

```sql
SELECT c.category, SUM(i.quantity) AS units
FROM inventory AS i JOIN categories AS c ON i.id = c.id
GROUP BY c.category ORDER BY c.category
```

Expected rows in order — Cable 42, Display 12, Input 44 and Office 13. The verified plan used a hash join and aggregation. Contrast the six matched pairs with the four result groups. For an indexed range with residual filtering use the measured 6,000-row experiment in [the benchmark report](PORTFOLIO_BENCHMARKS.md).

**1:25–2:10 · Physical storage**  
Open Engine, B+ Tree and enter the index name. The six rows fit in one leaf. Compare its actual page ID to Physical pages. Select a heap page and inspect slot offsets. Explain the 4096-byte limit, pin counts, eligibility and how inspection can warm the cache. The large tree fixture is separate.

**2:10–2:55 · Durability**  
Show Transaction history early enough to see the demo commit and rollback before the ring wraps. Show redo publication and synchronization. A clean startup should have an empty recovery view. Run the crash test in a terminal and explain how reopening twice verifies replay and retirement.

```sh
ctest --test-dir build -V -R '^inspection\.(scheduler|replay|tree)$'
```

**2:55–3:45 · Replication**  
Run the controlled three-process experiment. It creates an indexed table, commits a batch, stops a follower, compacts the leader, restores the follower, retries a receipt after failover and checks all members. The cancellation case also stops a leader during a paused transfer. Read the measured durations from this run.

```sh
STRATADB_TEST_INSTALL_TIMING=1 ctest --test-dir build -V -R '^replication\.(install|cancel)$'
```

For live Studio replica cards, use a separate [identified cluster](CLUSTER_IDENTITY.md) with client ports 18431–18433 and [configure Studio](STUDIO.md). The temporary demo above has no attached cluster. Do not imply the standalone inventory is replicated.

**3:45–4:00 · Evidence and scope**  
Show local results and the benchmark methodology. Show hosted checks only for the exact tested revision. State the limits of the fixed three-member local experiment.

## Capture checklist

After browser acceptance, capture 1440 × 960 views of the workspace, inventory result, selected plan step, catalog, index, heap slots, resident frames, transaction events, real recovery, replica progress and snapshots. Review all data before saving suitable images under `docs/screenshots/`. Never populate an empty panel with synthetic telemetry.
