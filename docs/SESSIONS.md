# Sessions and transaction admission

Each connection uses a `Session` over one embedded database. The session has its own ID, cancellation state, optional transaction ID, and admission lease. Its identity survives thread handoff. Calls on a single session are serialized. Separate sessions can hold overlapping read-only transactions and run overlapping reads against the committed catalog.

The scheduler admits requests in FIFO order. Consecutive readers can enter together. A queued writer prevents later readers from overtaking it. A writer reserves the database exclusively for its transaction or autocommit statement. Waiting does not hold the catalog lock. The queue holds up to 128 pending requests. Admission times out after five seconds by default, and sessions can configure the timeout. Cancellation wakes queued callers. Closing a writer session rolls back its private overlay and releases admission. Closing a reader releases its committed-state reservation.

The catalog lock is shared by readers and exclusive for mutations. A whole read statement holds a stable catalog view from binding through the last output row. A read-only transaction also prevents writes between its statements. Readers wait while a session owns the write overlay. Raw page latches keep their existing short-lived role. Read and write admission never depend on a wait-for cycle because a session holds at most one lease and cannot upgrade it.

```mermaid
sequenceDiagram
    participant R as Reader session
    participant S as Admission queue
    participant W as Writer session
    R->>S: Acquire shared lease
    W->>S: Request exclusive lease
    R->>S: Release committed-state lease
    S-->>W: Admit writer
    W->>W: Mutate private overlay and commit redo
    W->>S: Release exclusive lease
```

`BEGIN READ ONLY` reserves committed state. `BEGIN` reserves write access. `COMMIT` and `ROLLBACK` belong to the session that started the transaction. The older direct C++ database calls retain their fail-fast compatibility behavior. They observe the same catalog lock and cannot bypass an open read reservation or another owner's overlay. FIFO fairness applies to the session API.

Regular execution can finish an already-running statement before cancellation closes the session. Streaming scans check cancellation between rows and join candidates. Callbacks run synchronously under the lease and must not reenter the same session. A competing writer can proceed after the stream ends or the consumer returns false. Snapshot isolation, simultaneous writers, table locks, and a deadlock detector remain future work.
