# Local TCP server and protocol

Run the server against a relational database on IPv4 loopback. The default port is 7432 and the default worker count is eight.

```sh
./build/stratadb_server school.sdb 8818
./build/stratadb_remote 8818 'SELECT * FROM students'
```

The CLI also reads semicolon-delimited SQL from standard input over one connection. Python uses the standard library. A connection owns one engine session. Access to a connection must be serialized.

```python
from stratadb import connect

with connect(port=8818) as db:
    db.execute("INSERT INTO students VALUES (?, ?, ?)", (14, "O'Reilly", 9.1))
    for row in db.stream("SELECT id, name FROM students WHERE id >= ?", (10,)):
        print(row)
    plan = db.execute("EXPLAIN ANALYZE SELECT id FROM students WHERE id = ?", (14,)).plan
    print(plan["actual"], db.telemetry())
```

Set `PYTHONPATH=clients` when running the example from the repository. Placeholder values are sent as distinct typed fields and bound to SQL expression nodes. The SDK exposes explicit transactions via `begin()`, `commit()`, and `rollback()`. Closing an incomplete stream closes its connection. Consume a stream to completion to reuse the session.

## Frame format

All integers and IEEE-754 doubles use big-endian order. Every frame starts with a 12-byte header containing version (u8, currently 1), type (u8), zero flags (u16), nonzero request ID (u32), and payload byte count (u32, maximum 1 MiB). Responses echo the request ID. Strings are u32 byte length and UTF-8 data. Value vectors are u32 count followed by tagged values. Tags 0 through 5 denote NULL, Boolean (one byte), signed int32, signed int64, finite double, and string. Requests may bind up to 256 values.

| Type | Payload |
| --- | --- |
| 1 Execute | SQL string, then parameter vector |
| 2 Stream | SELECT string, then parameter vector |
| 3 Telemetry | Empty |
| 4 Inspect | View name and a three-value selector, offset and limit vector |
| 16 Columns | u32 count, then column names |
| 17 Row | Value vector |
| 18 Complete | u64 affected rows |
| 19 Error | u8 code, u32 SQL byte offset or all ones, message string |
| 20 Plan | Access, relation, index, bounds, estimates, operators, and actuals |

Plan payloads start with a u8 access code in order of sequential scan, lookup, range, nested-loop join, and hash join. Two strings name the relation and index. A range, when present, contains a column string and two signed i64 bounds. Optional fields start with a u8 presence flag. Three optional doubles follow the range for table rows, access rows, and cost. A u32 step count precedes steps, each with operation and relation strings and optional u64 input and output row counts. Optional actuals hold six u64 values in order of scanned rows, matched rows, emitted rows, join candidates, tracked bytes, and elapsed microseconds.

Columns precede row frames. Complete or Error terminates a request. A stream can emit rows before a terminal error. Clients that need an all-or-error result should use Execute. Error codes distinguish protocol, SQL syntax, constraint or argument, session state, and engine errors (1 through 5). Invalid headers close the connection. The server closes the connection after reporting invalid request payloads.

## Admission and metrics

The server caps workers at 64 and queues up to 64 accepted sockets. Socket I/O has a 30-second inactivity timeout. TCP flow control applies backpressure to a streaming reader. Disconnect requests cancellation and rolls back an open transaction through the existing session scheduler. SIGINT and SIGTERM stop admission and shut down active sockets. Each connection has its own session, and all writers use the engine's existing exclusive admission.

Telemetry reports admitted connections, active workers serving sockets, refusals, requests, errors, row frames, bytes sent, cumulative request microseconds, and sessions waiting for engine admission. This loopback protocol does not add authentication or TLS and is intended for local clients.

## Native inspection

Standalone request type 4 uses the existing string plus typed parameter row encoding. The string names the view. The parameters are a view-specific selector, BIGINT offset and BIGINT limit from 1 through 64. Responses reuse the columns, row, completion and error frames. Physical inspection reads committed metadata under the database lock and rejects incompatible write ownership. Page and tree inspection can populate buffers and affect cache counters.

The SDK exposes `db.inspect(view, index="", offset=0, limit=32)`. Views include `pages`, `tree`, `frames`, `buffer`, `scheduler` and `redo`. The tree preview uses breadth-first order and covers at most 256 nodes. Integer keys appear as decimal text. The scheduler reports current readers, writer presence, queue depth and cumulative admissions. Redo history is a newest-first ring of 128 server-local events. Times are milliseconds since server initialization. Restart clears the ring. Replay events occur only when the engine processes a published redo segment. Separate requests can observe different states.

### Runtime views

The selector argument is empty except for `tree` and `slots`. Pass a heap page ID as decimal text for slots. Slot directory offsets start at 32 and advance by 16 bytes. The payload range is half-open. Deleted and forwarding slots have no local payload. Heap page summaries include the free interval. An evictable frame is resident with zero pins at sample time. Page and tree reads may change residency and counters. Frame inspection samples the directory without fetching the page.

For `tree`, use the catalog index name and an optional sequence of zero-based child ordinals, such as `amount_idx/0/2`. The native implementation walks from the root and validates each step. The maximum depth for a requested path is 16. Each breadth-first preview reads at most 256 nodes after navigation. Depth zero identifies the original root. The height in levels is leaf depth plus one. Occupancy counts keys. Use `has_more` to page inside the preview and `truncated` to detect omitted descendants. Child ordinals can change across mutations.

`sessions` samples up to 128 registered live sessions per database. TCP workers are capped at 64. Additional embedded sessions still participate in admission but can lack detail. Queue positions are one-based. Times are steady-clock milliseconds with a process-dependent origin. Session counters count explicit commits and rollbacks. `transactions` returns the newest 128 lifecycle events, overwriting the oldest at capacity. Event sequence numbers are database-local. Session and transaction IDs are process-local. A statement completion records a successful autocommit operation, including reads. Only explicit transactions emit committing and committed. Failed requests without a known outcome are labelled failed. The inspecting connection itself can appear. Repeated polling opens sessions and advances history. Separate pages are independent samples.

`recovery` reports startup discovery, validation and completion for a committed redo file. Pages on the validation row count validated images. The completion count reflects pages replayed after successful database sync and WAL retirement. Elapsed microseconds start at recovery entry. See `redo` for the synchronization event. Clean startup has no replay rows. Corruption or I/O failure prevents startup and reports a category to stderr. No live gateway can inspect a server that failed to open. Standalone databases have no Raft generation. None of these histories is a durable audit log.
