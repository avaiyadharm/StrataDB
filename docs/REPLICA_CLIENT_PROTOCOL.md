# Replica client protocol

The optional TCP client listener is separate from the standalone SQL protocol and the Raft peer datagram protocol. Start each node with a dedicated client port. The listener is unauthenticated and intended for a trusted local machine only.

## Frame

A 16-byte big-endian header contains ASCII `SRDB`, version u32 (1), payload length u32, and caller correlation ID u32 (nonzero). The server emits at most one reply with the same ID and closes that connection. Requests are capped at 2,048 bytes and replies at 1 MiB. A process services at most 16 accepted connections, each with a six-second lifetime. Malformed headers close the connection. Malformed operation payloads receive `REJECTED`. A string encodes as a u32 length followed by bytes, and the SDK uses UTF-8.

| Operation byte | Remaining request payload |
| --- | --- |
| 1 | Status, no arguments |
| 2 | Local rows, table string |
| 3 | Quorum rows, table string |
| 4 | Typed mutation, kind u8, table string, signed i64 key, value string |

Mutation kinds are 1 create, 2 insert, 3 update and 4 delete. The server translates the typed request into the existing durable replicated command format. An accepted mutation acknowledges only after its current-term entry has committed and applied locally. Deterministic no-op results return `NO_CHANGE`.

The response begins with status u8, node u32, known leader u32 (zero when absent), term u64, and relevant index u64. Codes are `OK`, `COMMITTED`, `NO_CHANGE`, `NOT_LEADER`, `UNKNOWN`, `REJECTED`, `RESOURCE_EXHAUSTED`, and `UNAVAILABLE` in that order, starting at zero. Errors carry a message string. A status reply adds role u8 (follower, candidate, leader), last log index, commit index, election count, sent heartbeat count, and dropped datagram count as u64 fields. A u8 progress count precedes peer tuples `node u32, next u64, match u64`. Leader-only progress is a local observation.

A row reply adds mode u8 (local 0, quorum 1), truncated u8, row count u32, and typed rows using the existing SQL value encoding. It returns up to 64 rows from the selected table. The response index is the durable applied index at which the rows were inspected.

## Quorum reads and retries

A quorum read appends a fresh barrier in the current term. The replica waits for majority commitment and local application before inspecting rows on the same event loop. This orders the inspected state after the committed prefix through the barrier. Followers reject the request, and a leader without a quorum returns unavailable if its fresh barrier fails to complete within three seconds. Local inspection can succeed without a quorum and may be stale. The two modes never fall back to each other.

There is one outstanding mutating proposal or quorum barrier per replica. Resource exhaustion and an explicit not-leader response reject the current request before proposing it. If a mutation loses leadership, times out after submission, or loses its transport reply, its final outcome may be unknown. Legacy typed mutations have no durable request deduplication. Do not automatically replay uncertain writes. The client never follows endpoint addresses supplied over the wire.

## SQL operations

| Operation byte | Remaining request payload |
| --- | --- |
| 5 | Client ID string, positive sequence i64, statement count u8, then each SQL string and typed parameter row |
| 6 | Local SQL SELECT, SQL string and typed parameter row |
| 7 | Quorum SQL SELECT, SQL string and typed parameter row |

In SQL SELECT replies the existing mode and truncation bytes are followed by a column-name vector before the row count. Each parameter row is limited to 64 typed values. Write batches use the existing COMMITTED outcome. They add `IDENTITY_CONFLICT` (8), `STALE_REQUEST` (9), and `SEQUENCE_GAP` (10). A deterministic rolled-back batch returns `REJECTED` with a nonzero index. A syntactic or unsupported pre-proposal rejection has index zero. Status and fixed-schema operations retain their existing layouts. See [clustered SQL and request receipts](DISTRIBUTED_SQL.md) for retry semantics.

## Snapshot inspection

Operation 8 takes no arguments. After the standard success header the response contains 13 unsigned 64-bit fields in network byte order. The first seven give the included index and term, database bytes at capture, retained log entries, successful installations since restart, incoming bytes received, and expected incoming bytes. Three pairs follow in member order, giving acknowledged and total outgoing bytes for each peer. Zero total denotes no active transfer. The SDK exposes this through `cluster.snapshots(endpoint)`. Studio samples this separately from role and commit status, so observations may straddle a term change.
