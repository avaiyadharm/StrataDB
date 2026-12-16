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

Studio binds only to IPv4 loopback. Its data routes reject cross-origin browser requests and its SQL route opens a read-only engine session. It exports no physical pages, indexes' internal nodes, frame state, private transactions, or raw redo bytes. Query and replica previews show at most 64 rows, catalog lists show at most 100 tables, and each HTTP response is capped at 512 KiB. BIGINT values outside JavaScript's exact integer range are transmitted as decimal strings.

For replicated tables with a general schema, select **SQL SELECT** under **Replicas**, choose a node and consistency mode, and enter a SELECT statement. The result grid uses the replica's actual result schema and shows the applied index. Choose the current leader when requesting quorum consistency. Studio preserves full-width BIGINT values and remains read-only.
