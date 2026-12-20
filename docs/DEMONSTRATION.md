# Four-minute StrataDB recording script

## Before recording

Use disposable data on a trusted local machine. Hide private paths and notifications. Prebuild from the repository root with `make build`. Prepare the README diagram, [measurements](PORTFOLIO_BENCHMARKS.md#source-archive-recheck-at-f444a1f), [Storage](https://github.com/avaiyadharm/StrataDB/actions/runs/50033686041) and [Runtime](https://github.com/avaiyadharm/StrataDB/actions/runs/50033686051) results in separate tabs.

Start the recovery fixture in its own terminal and open the printed URL in a second Studio tab. Leave the terminal waiting. This creates an interrupted and recovered standalone database and a separate three-process cluster.

```sh
python3 tests/browser_acceptance.py build-release --serve
```

Start screen recording with Shift+Cmd+5 on macOS. Choose a window or area that includes both Studio tabs and the terminal. Keep the microphone on for narration. Pause on each result long enough to read it.

## 0:00–0:25 · Architecture

Show the README diagram and trace a path from Studio to storage.

> I built StrataDB to answer two questions. How does a SQL query find its rows on disk? And what happens if a process stops halfway through a write? The standalone C++ engine handles SQL and recovery. A separate three-member Raft experiment explores replicated writes. Studio lets us inspect both through a read-only gateway.

## 0:25–0:50 · Launch

In a second terminal at the repository root run `make demo`. Open http://127.0.0.1:7410 and show **SQL server connected**. When using an already running demo, show the printed address instead of starting a duplicate. For a busy port use `make demo PORT=0` and open the new printed address.

> This starts a temporary warehouse with 2,048 products across four categories. The setup commits the data, gathers statistics and rolls back one stock update. Each sample in this menu runs against the live database.

## 0:50–1:30 · Access paths

In **SQL workspace** select **Product lookup**, **Stock range** and **Stock scan** in turn. Run each with Cmd+Enter or Ctrl+Enter, then click **Explain analyze**. Use one statement at a time.

```sql
SELECT id, item, quantity FROM inventory WHERE id = 102
```

```sql
SELECT id, item, quantity FROM inventory WHERE id >= 101 AND id <= 105 ORDER BY id
```

```sql
SELECT COUNT(*) AS products FROM inventory WHERE quantity > 0
```

Expect Monitor 0102 with 17 units, five ordered IDs 101–105 and a count of 2,028. Point to index_lookup, index_range and sequential_scan respectively.

> The first query can locate one product through its primary key. With two bounds the engine can walk a range in key order. The last query asks about stock across the warehouse. The plan scans the table, and 2,028 products have positive quantities. These row counts and the chosen access paths come from the engine.

## 1:30–2:00 · Join

Select **Warehouse totals**, run it and open **Explain analyze**. Switch between **Results** and **Execution plan** beneath the editor. Open **Execution plans**, select the hash join and click **Fit**. Show the benchmark table briefly for the separate nested-loop comparison.

```sql
SELECT c.category, SUM(i.quantity) AS units
FROM inventory AS i JOIN categories AS c ON i.category_id = c.id
GROUP BY c.category HAVING SUM(i.quantity) > 10000
ORDER BY c.category
```

Expect Audio 25,585, Displays 25,502, Input 25,621 and Office 25,538.

> Here the engine joins inventory to categories and groups the matches into four totals. A hash join spends memory building a lookup structure. In a separate 12,000-row benchmark it took about 79 milliseconds, compared with 1,408 milliseconds for nested loops. This warehouse screen shows the selected plan only.

## 2:00–2:40 · Storage

Open **Database explorer → inventory → Inspect** on the displayed primary index. Choose **Expand**, select a leaf from the numbered strip and compare its page and next-leaf identifiers. Exit focus and close the inspector. In **Storage engine**, choose **Physical pages**, a heap page and **Inspect slots**. Switch to **Buffer frames**. Use the visible IDs, which may vary.

> An internal B+ Tree page routes a lookup to a leaf. A matching entry identifies a heap page and a slot. The slot directory lets the engine move record bytes while keeping the reference stable. These pages are four kibibytes each. In memory, a guard pins the frame during access. Look at the pin count and eviction eligibility here. Inspection can itself bring pages into memory.

## 2:40–3:05 · Recovery

Briefly show **Transaction history** in the warehouse. Switch to the fixture tab and open **Recovery → Startup recovery**. The rehearsal reported complete, 8,280 bytes and two pages. Read the live values. The bounded event history may have rotated since startup.

> The earlier update tried to set monitor stock to zero. Rolling it back left 17 units. This second database was deliberately interrupted after publishing redo. Startup recovered the committed page images. Reapplying an image is safe if a previous attempt had already written that page.

## 3:05–3:35 · Replication

Open **Raft cluster** on the fixture. Identify one leader and two followers. Show the leader’s snapshot index. Select the current leader under **Node**, **SQL SELECT** under **Input**, then **Quorum confirmed** and **Read rows**.

```sql
SELECT * FROM stock
```

Expect id 1 and quantity 42. The captured run elected node 1 with snapshot index 2. Elections can change the leader.

> This separate cluster committed a batch that created the stock table and inserted one row. The leader compacted its history at this snapshot boundary. A lagging follower can install an image and replay the remaining entries. The quorum-confirmed read returns 42 units.

## 3:35–4:00 · Evidence

Show the two workflow summaries and the README benchmark table.

> All four hosted storage configurations passed 53 tests each. Browser and container integration also passed. In a 60-row loopback trial series, batching four rows delivered about four times the row throughput. These measurements reflect local workloads. The engine allows one writer, and the replication experiment uses fixed membership.

Stop recording. In the fixture terminal press Return once to disconnect SQL and again to stop the gateway and replicas. Stop the warehouse with Ctrl+C. Review the video for readable text and private information before sharing it.

## Studio gallery

These local captures show the redesigned interface. The subtree, startup recovery, mobile overview and cluster images use the separate live test fixture. The linked hosted runs document the earlier build. For comparison see the [previous landing screen](screenshots/before.jpg) and [previous query layout](screenshots/before-query.jpg).

| Topic | Captures at 1440 × 960 |
| --- | --- |
| Workspace | [Overview](screenshots/overview.jpg) · [Editor](screenshots/editor.jpg) · [Light](screenshots/light.jpg) · [Mobile](screenshots/mobile.jpg) |
| Comparison | [Previous SQL workspace](screenshots/previous-sql.jpg) · [Previous tree](screenshots/previous-tree.jpg) |
| On a phone | [SQL results](screenshots/mobile-sql.jpg) · [Tree navigation](screenshots/mobile-tree.jpg) |
| Query execution | [Warehouse](screenshots/warehouse.jpg) · [Integrated plan](screenshots/integrated.jpg) · [Plan](screenshots/plan.jpg) · [Catalog](screenshots/catalog.jpg) |
| Physical layout | [Tree](screenshots/tree.jpg) · [Subtree](screenshots/subtree.jpg) · [Pages](screenshots/pages.jpg) · [Slots](screenshots/slots.jpg) · [Frames](screenshots/frames.jpg) |
| Scheduling | [Sessions](screenshots/sessions.jpg) · [Transactions](screenshots/transactions.jpg) · [Admission](screenshots/admission.jpg) |
| Durability | [Redo](screenshots/redo.jpg) · [Recovery](screenshots/recovery.jpg) · [Replicas](screenshots/replicas.jpg) |
