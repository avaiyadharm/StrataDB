# StrataDB Studio

Studio serves a local read-only workspace for SELECT, EXPLAIN, EXPLAIN ANALYZE, catalog metadata, and replica inspection. It calls the native SQL and replica servers through the Python SDK. It needs no frontend build step or external data service.

## Disposable inventory demo

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
python3 studio/demo.py --server ./build/stratadb_server
```

Open [http://127.0.0.1:7410](http://127.0.0.1:7410) and run `SELECT * FROM inventory`. The demo creates an isolated temporary database and seeds six inventory rows using real transactions. It removes its temporary directory when stopped normally. To inspect the plan, use `SELECT * FROM inventory WHERE id = 2` and choose Explain analyze. The Catalog tab reads the native SQL catalog.

For an existing standalone server and optional replicas:

```sh
python3 studio/server.py --sql-port 7432 \
  --replica-port 18431 --replica-port 18432 --replica-port 18433
```

The Replicas tab reads live roles, terms, log and application positions, and leader-observed peer progress. Choose local inspection or a quorum-confirmed read explicitly. Studio shows the returned mode, node, term, and applied index. When no replica endpoints are configured, the tab shows that state.

Studio defaults to IPv4 loopback. The authenticated container gateway listens in its private namespace with only a host loopback port published. Its data routes reject cross-origin browser requests and its SQL route opens a read-only engine session. Engine views expose bounded native metadata and index keys. They omit raw payloads, SQL parameters and redo bytes. Treat index keys as potentially sensitive. Query and replica previews show at most 64 rows, catalog lists show at most 100 tables, and each HTTP response is capped at 512 KiB. BIGINT values outside JavaScript's exact integer range are transmitted as decimal strings.

For replicated tables with a general schema, select **SQL SELECT** under **Replicas**, choose a node and consistency mode, and enter a SELECT statement. The result grid uses the replica's actual result schema and shows the applied index. Choose the current leader when requesting quorum consistency. Studio preserves full-width BIGINT values and remains read-only.

## Walkthrough for a local demonstration

Start the disposable demo described above. Use **Catalog** to open inventory and copy its primary index name. In **Query**, run the statement below and select **Explain analyze**. Select the scan and projection operators to compare their reported properties.

```sql
SELECT item, quantity FROM inventory WHERE id = 2
```

The expected row is Monitor with quantity 12. Under **Engine**, choose B+ Tree and enter the index name. Select a node and compare its page number with **Physical pages**. The table shows decoded slot counts for heap pages. Select **Buffer frames** to see which pages are resident. Viewing the tree and pages can itself warm the buffer pool. The sample is small enough that a single leaf is expected.

Use **Session admission** to observe admitted readers, an exclusive writer and queue depth. **Redo history** shows the latest server-local write, publication, sync and checkpoint events. Empty history is valid after a clean restart. **Replicas** requires configured replica endpoints. Its snapshot fields are separate from the standalone database. For a three-member run see [local deployment](LOCAL_DEPLOYMENT.md).

Run `make demo` for the warehouse sample selector. Ordinary gateways return an empty sample list. Click an index in Catalog to open its root. The [walkthrough](DEMONSTRATION.md) includes captured pages, plans, recovery and cluster views.

For browser verification use `python3 tests/studio_browser.py build/stratadb_server`. Set `CHROME` to an executable path if Chrome is outside the test's search paths. The test creates a fresh profile, starts a disposable SQL server and checks a result, plan selection, catalog and a real metadata page. Capture the query, plan, tree, buffer and cluster screens only after verifying the session against live data.
