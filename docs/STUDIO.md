# StrataDB Studio

Studio serves a local read-only workspace for SELECT, EXPLAIN, EXPLAIN ANALYZE, catalog metadata, and replica inspection. It calls the native SQL and replica servers through the Python SDK. It needs no frontend build step or external data service.

## Start the warehouse workspace

Run `make demo` and open [Studio](http://127.0.0.1:7410). Choose **Warehouse totals**, then press Ctrl+Enter or Cmd+Enter. This demo has 2,048 products. The smaller six-row example below uses a different seed.

![SQL workspace with the four warehouse totals](screenshots/warehouse.jpg)

- **Overview** shows a snapshot of catalog, buffer, redo and replica data. Refresh to sample again. Connection and session checks repeat every 15 seconds while the page is visible. Frame occupancy covers the displayed inspection window. Buffer hit rate uses native hits divided by hits plus misses.
- **SQL workspace** keeps the catalog beside the editor. Press Ctrl+Space to insert a catalog identifier. Adjust height with the slider or its arrow keys. Select a cell with Enter for details or copy it with Ctrl+C or Cmd+C. Drag a column edge to resize it. **Copy rows** and **CSV** operate only on returned rows. CSV represents NULL as an empty field. Import untrusted CSV as text to avoid spreadsheet formula interpretation and preserve long integers.
- **Database explorer** searches table and column names. Select a table to generate a SELECT, preview rows or inspect an index. The SQL workspace has a separate Explorer toggle.
- **Execution plans** keeps the last explained statement in this tab. Select a step, drag the background to pan, zoom, fit or open **Plan JSON**. Arrows follow the reported step order. Native elapsed time applies to the plan as a whole. Browser round trip covers the gateway request and response decoding. Rendering follows the measurement. No individual operator timings are inferred.
- **Storage engine** links frames and index nodes to physical pages. Tree edges connect returned nodes only. Use **Next** for the next metadata window or the **Child page** selector and **Open child** to request a branch. A truncated view cannot establish the size of the full tree. Heap diagrams use decoded directory and free-space boundaries. They omit payload contents.
- **Transactions** separates current sessions, scheduler counts and bounded transaction history. Queue positions appear when reported. The scheduler supplies a combined waiting count.
- **Recovery** separates runtime redo history from replay at startup. Monotonic times are local to a process. **Raft cluster** inspects a separate database. Leader-side lag compares the leader’s last log index with its recorded match index for a peer. It does not measure wall-clock delay.

Use Ctrl+K or Cmd+K to search commands. Escape dismisses the dialog, drawer or properties panel. Settings control SQL font size and desktop panel widths. Only appearance and layout preferences persist locally. On small screens navigation opens as a drawer and wide tables scroll inside their panels. The editor highlights SQL without modifying or formatting the statement.

## Working across statements

**+ New** creates an independent statement with its own last results, last plan and latest message. Rename it or close it from the tab strip. **Focus editor** hides the explorer temporarily. Switch between **Results**, **Execution plan** and **Messages** below the editor. On an error, Messages opens while the previous successful results remain available. Check the earlier-execution warning after editing a statement. A newer execution in the same tab supersedes an outstanding request.

**History** keeps the latest 30 completed, non-superseded requests in memory for this browser page. Each entry shows a preview, local time, outcome, browser round trip and row count when available. Select an entry to reopen the statement in a new query tab without executing it. Closing a query tab leaves its history entries intact. **Clear history** removes those entries while leaving open statements and results intact. Reloading clears both tabs and history. SQL text and results are never saved as layout preferences.

Open Settings to switch between compact and comfortable rows. Only the returned preview is available for copying and export. The schema explorer shows declared types and constraints. The result grid does not infer SQL types from the text of a cell.

![Integrated warehouse execution plan](screenshots/integrated.jpg)

## Exploring physical storage

Open **Database explorer → inventory** and select the primary index. The initial graph frames a readable group of siblings. The numbered strip lists returned pages in native order. Choose a page to center it and inspect its keys, occupancy and child identifiers. Next-leaf labels report native links separately from parent edges. **Fit** shows every node in this response, **Reset** restores readable framing and **Expand** provides a larger canvas. Tab to the diagram and use the arrow keys to pan or + and − to zoom. The height slider supports arrow keys on desktop.

Breadcrumb child positions start at one. The native index path uses zero-based ordinals. **Focus subtree** requests metadata below a selected node. **Return to root** restores the original index. A response contains up to 32 entries from a traversal bounded at 256 nodes. A child marked outside the view can be requested directly. Missing connections outside this window do not imply absent children.

![Expanded inventory tree](screenshots/tree.jpg)

**Buffer frames** summarizes only the returned window. Search for an exact frame or page ID, then choose a state filter. A dirty frame can also be referenced or pinned. **Physical pages** shows heap intervals as [start, end) with byte counts and percentages of the full 4,096-byte page. The payload region is a boundary, not a measurement of live record bytes. Use **Inspect slots** for the decoded directory. Inspecting pages may change residency.

## Disposable inventory demo

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
python3 studio/demo.py --server ./build/stratadb_server
```

Open [http://127.0.0.1:7410](http://127.0.0.1:7410) and run `SELECT * FROM inventory`. The demo creates an isolated temporary database and seeds six inventory rows using real transactions. It removes its temporary directory when stopped normally. To inspect the plan, use `SELECT * FROM inventory WHERE id = 2` and choose Explain analyze. Database explorer reads the native SQL catalog.

For an existing standalone server and optional replicas:

```sh
python3 studio/server.py --sql-port 7432 \
  --replica-port 18431 --replica-port 18432 --replica-port 18433
```

Raft cluster reads live roles, terms, log and application positions, and leader-observed peer progress. Choose local inspection or a quorum-confirmed read explicitly. Studio shows the returned mode, node, term, and applied index. When no replica endpoints are configured, the tab shows that state.

Studio defaults to IPv4 loopback. The authenticated container gateway listens in its private namespace with only a host loopback port published. Its data routes reject cross-origin browser requests and its SQL route opens a read-only engine session. Engine views expose bounded native metadata and index keys. They omit raw payloads, SQL parameters and redo bytes. Treat index keys as potentially sensitive. Query and replica previews show at most 64 rows, catalog lists show at most 100 tables, and each HTTP response is capped at 512 KiB. BIGINT values outside JavaScript's exact integer range are transmitted as decimal strings.

For replicated tables with a general schema, select **SQL SELECT** under **Raft cluster**, choose a node and consistency mode, and enter a SELECT statement. The result grid uses the replica's actual result schema and shows the applied index. Choose the current leader when requesting quorum consistency. Studio preserves full-width BIGINT values and remains read-only.

## Walkthrough for a local demonstration

Start the disposable demo described above. Use **Database explorer** to open inventory and copy its primary index name. In **SQL workspace**, run the statement below and select **Explain analyze**. Select the scan and projection operators to compare their reported properties.

```sql
SELECT item, quantity FROM inventory WHERE id = 2
```

The expected row is Monitor with quantity 12. Under **Storage engine**, choose B+ Tree and enter the index name. Select a node and compare its page number with **Physical pages**. The table shows decoded slot counts for heap pages. Select **Buffer frames** to see which pages are resident. Viewing the tree and pages can itself warm the buffer pool. The sample is small enough that a single leaf is expected.

Use **Session admission** to observe admitted readers, an exclusive writer and queue depth. **Redo history** shows the latest server-local write, publication, sync and checkpoint events. Empty history is valid after a clean restart. **Raft cluster** requires configured replica endpoints. Its snapshot fields are separate from the standalone database. For a three-member run see [local deployment](LOCAL_DEPLOYMENT.md).

Run `make demo` for the warehouse sample selector. Ordinary gateways return an empty sample list. Click an index in Database explorer to open its root. The [walkthrough](DEMONSTRATION.md) includes captured pages, plans, recovery and cluster views.

For browser verification use `python3 tests/studio_browser.py build/stratadb_server`. Set `CHROME` to an executable path if Chrome is outside the test's search paths. The test creates a fresh profile, starts a disposable SQL server and checks a result, plan selection, catalog and a real metadata page. Run `make browser` with Python Playwright and Chrome installed for both browser suites. The second suite creates three disposable replicas, checks the inspector and simulates a standalone disconnect.
