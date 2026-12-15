# Raft consensus and storage

`stratadb_raft` owns the fixed-member consensus state machine. The caller provides monotonic milliseconds, randomized timeout seeds, durable storage, and a delivery loop. One owner serializes node calls. Tests can advance time and deliver messages directly.

## Election and replication

A follower accepts a vote only if it has not voted for another candidate in the term and the candidate's last log term and index are at least as recent as its own. An election increments the term and records the self-vote before requests leave the node. Higher-term messages update durable state before an RPC reply. A candidate becomes leader with two distinct votes. Valid current-term AppendEntries updates the follower's deadline.

```mermaid
stateDiagram-v2
    [*] --> Follower
    Follower --> Candidate: election deadline
    Candidate --> Candidate: retry in a new term
    Candidate --> Leader: majority votes
    Candidate --> Follower: leader or higher term
    Leader --> Follower: higher term
```

Each leader appends a barrier in its current term. Per-follower next indexes choose the replication probe. A follower checks the previous index and term, keeps identical entries, and replaces a conflicting uncommitted suffix only upon receiving replacement entries. Successful responses raise the peer's match index monotonically. A failure can move a current probe backward, using the follower's conflict hint. The leader commits the majority match index only if that entry belongs to the leader's current term. That also commits earlier entries in its prefix. Followers only advance commit through entries covered by a successful AppendEntries probe.

The deterministic tests check unique leaders per term, append-only leader logs, log matching, leader completeness, and identical entries at each applied index. The randomized test runs 24 replayable seeds, each with eight disturbance rounds. The standalone consensus tests use a reference state machine. The replication tests use actual database files.

## Durable state image

The Raft state file is little-endian. The versioned header stores magic, format version, node ID, three sorted voter IDs, current term, vote and entry count. Every entry records its index, term, kind, payload length and payload. A 64-bit FNV-1a checksum covers the entire preceding image and detects accidental corruption. The file is bounded to 64 MiB and the core bounds the log to 100,000 entries and commands to 64 KiB.

The writer takes an advisory file lock through a companion lock file. To update state, it writes a unique temporary sibling, synchronizes it, renames it over the published state, and synchronizes the directory. A successful call precedes any dependent RPC acknowledgment. The loader ignores unpublished files left by interruption and rejects a corrupt or truncated published image. A storage failure faults the node until reopen because a failed sync can leave publication uncertain.

Each durable mutation rewrites the full image. This keeps suffix replacement and term/vote changes simple to recover at the cost of write amplification. Snapshot installation, log compaction, and long-running operation past the bounded log are deferred. Do not manually truncate a replica state file.

## Peer protocol

A little-endian 28-byte header carries four-byte magic, one-byte version, one-byte RPC kind, two zero flag bytes, two u32 node IDs, a u64 term, and a u32 payload length. Payloads use explicit integer widths. Vote messages carry log coordinates or a Boolean reply. AppendEntries carries the previous index and term, leader commit index, count, and entries. The response carries the previous probe index, matched index, rejection hint and Boolean status. Vote replies are correlated by peer and term. Append responses use peer, term, and probe coordinates. An independent request ID is not used.

The in-process codec handles bounded batches. The loopback runner sends one entry per datagram and caps the datagram at 4 KiB, below the codec maximum. It validates exact length, source port, destination membership, and payload sizes. Socket I/O is nonblocking and the receive loop has a per-cycle quota. Elections and scheduled probes retry through loss. The local state actor does synchronous durability work and applies at most one entry per cycle, so one filesystem stall can still delay heartbeats. There are no unbounded socket queues or per-peer threads in the runner.
