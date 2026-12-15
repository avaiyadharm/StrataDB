# Embedded relational engine

The database owns one buffer pool and one exclusively locked file. Relational files have a versioned metadata page that identifies the catalog heap. Each table has a persistent ID, and its heap pages record that ID. The disk manager builds the page ownership directory during its initial validation pass. Opening a table visits its own heap pages and validates its forwarding graph. Heap owners share the allocator and buffer pool.

```mermaid
flowchart TD
    Input["Embedded SQL or C++ API"] --> Database["Database"]
    Database --> Catalog["Catalog heap"]
    Database --> Table["Table heaps"]
    Database --> Index["B+ Tree indexes"]
    Catalog --> Pool["Shared buffer pool"]
    Table --> Pool
    Index --> Pool
    Pool --> Disk["Database file"]
```

## Catalog, ownership, and lifetime

The catalog uses reserved owner ID 1 and the existing binary record codec. Its typed records hold table schemas, index names and anchors, and retired IDs. A single ID sequence covers table and index identities. Bootstrap scans catalog records and binds all active indexes to their owning table. Reopen checks for unknown owners, uncataloged index pages, malformed schemas, and inconsistencies between the heap and index. Current startup validation scans the file and verifies all index entries.

Table-owned heap pages are self-identifying. A per-table linked page chain would reduce the work needed to reconstruct the directory, but allocation would also have to persist changes to the links. The ownership directory avoids link maintenance and makes it straightforward to reject cross-table forwarding. A row identifier combines the table ID and physical page and slot. Dropping a table returns its heap and index pages to the allocator. The table ID is retired, so an old row identifier cannot resolve after physical page reuse.

A database mutex serializes each C++ API operation. The SQL shell executes statements serially. Clients sharing one database handle should serialize calls to the SQL statement interface, which can make several API calls while binding. The existing disk manager and page guards retain their locking rules.

## Constraints and index maintenance

The typed schema validates field count, integer bounds, exact integer-to-double conversions, finite doubles, string byte limits, and nullability. Negative zero is normalized. Primary keys are unique and non-null. Nullable unique columns allow several nulls.

A multi-row statement preflights types, record size, and uniqueness before mutating the heap. Primary integer keys receive persistent indexes automatically. Other integer columns support named indexes, and uniqueness falls back to a scan where an index is absent. Insert, update and delete maintain heap and index entries while holding the database mutex. Update and delete first identify their target rows so an indexed key change cannot cause a row to be visited twice. Reopen compares each index entry to the owning table and checks the expected entry count. Null keys are omitted.

## Execution path

SQL input is tokenized with byte positions and parsed into a typed statement. Binding resolves table and column names and normalizes literal values. The planner chooses a B+ Tree lookup or range scan for a compatible integer comparison. Other predicates use the heap's streaming scan. Both access paths apply the same bound predicate before projection.

For example, in `SELECT name FROM students WHERE id = 100`, the primary-key index provides matching record IDs. The table heap resolves each ID through the shared buffer pool, follows a relocation if present, decodes the record, and projects `name`. A point lookup traverses the height of the B+ Tree and any matching leaf span. A sequential scan tests each row and uses bounded scan state. The public result collects selected rows in memory. The planner uses rules and has no cost model.

## Durability boundary and recovery design

The embedded engine offers explicit `sync()` and synchronized close in the shell. A physical failure during a compound mutation poisons the handle. A subsequent reopen may reject an inconsistent file. Constraint failures discovered before mutation leave the database usable.

A future write-ahead log must put the record describing a page change on durable storage before that page is flushed. Recovery needs a durable commit marker and a single transaction boundary covering the catalog, allocation, heap, and index. An initial recovery design should evaluate before and after page images, page LSNs, ordered redo and undo, and exclusive ownership by a single writer. With a steal buffer policy, an uncommitted dirty page can reach disk and requires undo. With no-force commit, committed updates can remain buffered and require redo. Crash tests should kill an isolated writer at log append, log sync, data flush, and checkpoint boundaries and verify both heap and index contents across restart. WAL, transactional DDL, and crash recovery remain unimplemented.
