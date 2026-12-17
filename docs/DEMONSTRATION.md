# From a SQL query to disk and recovery

Use a four-minute recording with two disposable environments. Keep personal paths and credentials outside the capture. These screenshots came from the running application. The video remains to be recorded.

## Prepare both terminals

Before recording, run `make build` to finish compilation. Start the recording and run `make demo` from the repository root. Open the printed loopback URL. Once the build finishes, run the following in another terminal and open its separate URL in a second tab.

```sh
python3 tests/browser_acceptance.py build-release --serve
```

The first tab uses standalone warehouse data. The second uses a recovered standalone database and a separate three-member local replica cluster. Leave both processes running during the recording.

## 0:00–0:35 · Check the rollback

Select **Product lookup** in the first tab. Run the query with Cmd+Enter or Ctrl+Enter.

```sql
SELECT id, item, quantity FROM inventory WHERE id = 102
```

The seed transaction committed 2,048 products. A later update set this monitor's quantity to zero and rolled back. Show Monitor 0102 with 17 units, then open Explain analyze and point out the index lookup.

## 0:35–1:25 · Follow the work

Select **Warehouse totals** and run this query. Studio adds the EXPLAIN prefix when you choose a plan action.

```sql
SELECT c.category, SUM(i.quantity) AS units
FROM inventory AS i JOIN categories AS c ON i.category_id = c.id
GROUP BY c.category HAVING SUM(i.quantity) > 10000
ORDER BY c.category
```

Read the four totals in order — Audio 25,585, Displays 25,502, Input 25,621 and Office 25,538. Select the hash join and compare its 2,048 matched rows with the four final groups. The view follows ordered native steps. Timing varies. **Stock range** returns IDs 101 through 105 via the index. **Stock scan** counts 2,028 products with positive stock.

## 1:25–2:15 · Inspect storage

Select inventory in Catalog. Use its index button to open the B+ Tree. Follow a branch to a leaf. Switch to physical pages, select a heap page and inspect slots. Show how directory offsets locate records inside 4 KiB pages. Open Frames and explain why pinned frames cannot be evicted. Inspection itself can warm the buffer pool.

## 2:15–3:00 · Show recovery

Switch to the second tab. Open the recovery view and show the replayed pages from a process interrupted after durable redo publication. The captured run replayed two pages. Use the printed index name for the larger tree. The first response is capped at 256 nodes. Expand a subtree to see more. Show a transaction event and distinguish it from the current session list.

## 3:00–3:45 · Check the replicas

Show the leader, both followers and the leader's compacted boundary. Run `SELECT * FROM stock` in the replica query view. The committed batch created row (1, 42). The warehouse is independent. Press Return once in the second terminal and wait for Studio to report the standalone disconnect. Press Return again to close the remaining fixture. Stop the first demo with Ctrl+C.

## 3:45–4:00 · Explain the limits

Show the [local measurements](PORTFOLIO_BENCHMARKS.md) with the workload sizes. The replicated experiment has fixed membership and uses loopback. For a longer technical demonstration, run the checks below to show crash replay, follower catch-up and interrupted transfer separately.

```sh
ctest --test-dir build-release -V -R '^inspection\.(scheduler|replay|tree)$'
STRATADB_TEST_INSTALL_TIMING=1 ctest --test-dir build-release -V -R '^replication\.(install|cancel)$'
```

## Narration cues

- **Opening.** “I built StrataDB to see what happens between a SQL statement and a durable page. This command starts a temporary warehouse. The monitor has 17 units because the attempted update rolled back.”
- **Query.** “The point lookup follows an index. Now watch 2,048 joined rows become four category totals. I can select each step to compare estimated and measured rows.”
- **Storage.** “This branch points to real leaf pages. Inside a heap page the slot directory locates records. A pinned frame has to stay resident.”
- **Recovery.** “I switched to a database that was interrupted after publishing redo. This panel reports what startup actually replayed.”
- **Replication.** “These are separate local processes. A committed batch stored 42 units. The snapshot boundary tells us where the leader compacted its history.”
- **Closing.** “All four hosted storage configurations passed 53 tests each. On a separate 6,000-row workload the index visited 21 candidates for the same five rows as the scan. These are local measurements.”

## Exact supplementary queries

Run these on the warehouse tab. Select Explain analyze separately for each statement.

```sql
SELECT id, item, quantity FROM inventory WHERE id >= 101 AND id <= 105 ORDER BY id
```

```sql
SELECT COUNT(*) AS products FROM inventory WHERE quantity > 0
```

## Studio gallery

| Topic | Captures at 1440 × 960 |
| --- | --- |
| Query execution | [Warehouse](screenshots/warehouse.jpg) · [Plan](screenshots/plan.jpg) · [Catalog](screenshots/catalog.jpg) |
| Physical layout | [Tree](screenshots/tree.jpg) · [Subtree](screenshots/subtree.jpg) · [Pages](screenshots/pages.jpg) · [Slots](screenshots/slots.jpg) · [Frames](screenshots/frames.jpg) |
| Scheduling | [Sessions](screenshots/sessions.jpg) · [Transactions](screenshots/transactions.jpg) · [Admission](screenshots/admission.jpg) |
| Durability | [Redo](screenshots/redo.jpg) · [Recovery](screenshots/recovery.jpg) · [Replicas](screenshots/replicas.jpg) |
