# Serialized transactions and recovery

Use a no-steal, force, physical redo design. The relational database serializes a full statement and reserves the database for the owning write session during an explicit transaction. Other sessions wait for admission or reach their timeout. Direct legacy API callers retain fail-fast behavior. Page latches continue to protect frames independently of transaction ownership.

Every changed image enters a bounded private overlay at the disk manager. This includes write-through heaps, dirty index evictions, catalog writes, allocations, and freed pages. Reads consult the overlay first. Rollback discards the overlay and reconstructs the cache, allocation directory, and catalog while retaining the file lock. A failed ordinary SQL statement aborts its explicit transaction. C++ clients can use the statement wrapper to apply the same failure rules to a group of API calls. Identifiers returned for uncommitted rows are provisional. A session may move between worker threads. Closing it rolls back any active write transaction.

Commit drains dirty frames into the overlay. It writes complete page after-images into a private staging file, synchronizes the file, publishes the committed log without overwriting an existing log, and synchronizes the parent directory. Only then may it change the database file. It writes the images, synchronizes the database, retires the log and synchronizes the directory before acknowledging success. This is a quiescent checkpoint on every successful commit. No uncommitted data reaches the database file, so startup uses redo without undo.

Recovery runs under the file lock before catalog or heap validation. A published WAL is checked in full before any image is replayed. A crash during replay leaves the same WAL available for another idempotent recovery. A crash before publication has no committed WAL. After publication, an I/O or acknowledgment failure may leave the caller with an unknown outcome. Reopen resolves it from the published log and database.

The transactional file format is version 3. Older relational format 2 is rejected by the transactional API until exported and reloaded through compatible tools. Existing raw storage format 1 keeps its existing API. The format distinction stops older binaries from opening a transactional database while a commit requires recovery. Database files must stay with their sidecars until recovery finishes.

An in-memory overlay trades memory and per-commit I/O for a straightforward ordering guarantee. A steal buffer with undo, group commit, and concurrent writers require a different design. This implementation targets process-crash recovery on local POSIX filesystems with functioning fsync. It provides no device-failure guarantee.

See the [binary log layout and checkpoint rules](WAL_FORMAT.md) and [SQL syntax](SQL_GRAMMAR.md).

## Transfer example

```sql
CREATE TABLE accounts (id INTEGER PRIMARY KEY, balance BIGINT NOT NULL);
INSERT INTO accounts VALUES (1, 1000), (2, 2000);
BEGIN;
UPDATE accounts SET balance = balance - 100 WHERE id = 1;
UPDATE accounts SET balance = balance + 100 WHERE id = 2;
COMMIT;
```

Reopen the file and query the account balances. The expected values are 900 and 2100. Running the same two updates followed by `ROLLBACK` leaves the values from before that transaction.
