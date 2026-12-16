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

Each durable mutation rewrites the state image. This keeps suffix replacement and term/vote changes simple to recover at the cost of write amplification.

## Snapshot boundaries in the consensus core

The consensus core can persist a verified snapshot boundary and retain only the suffix after that absolute index. The retained entry count and the last absolute index are separate. The entry at the boundary supplies the last log term for election freshness when the suffix is empty. Absolute indexes fit the native catalog's signed 64-bit applied-index field.

State images with a boundary use format 3 and require the persistent cluster UUID. The boundary stores the included index, included term, database length, and the snapshot envelope checksum. State images without a boundary keep their existing format. A new boundary can replace the previous one only after its entry is committed and applied and the state-machine owner verifies the artifact. Publication replaces the state image containing the boundary and suffix in one durable update. A crash before the replacement leaves the previous state image authoritative. After replacement the boundary's artifact must remain readable and the state machine must be at least as advanced as the boundary. The owner verifies those conditions before Raft resumes at that index. A missing or invalid artifact blocks startup.

A compacted follower can return a forward probe hint when the requested prefix has been discarded. The leader gains match credit only after a successful AppendEntries. If the leader lacks the log entries needed by a follower, the core reports the snapshot that would be required and omits that follower's unavailable probes. Other peers continue receiving ordinary probes.

The native replica operator supports [local snapshot export](RAFT_SNAPSHOTS.md). Live peer transfer, receiver installation, and operator-enabled compaction remain pending. The replica runner still retains full log history and rejects a compacted state image at startup because its installation and recovery owner is unavailable.

The regression tests exercise absolute indexes beyond the retained-entry limit, voting on a fully compacted log, suffix application, forward probes, a rejected compaction write, and restart using a real snapshot and durable state image. On macOS, all 47 CTest cases passed in Debug, Release, and combined AddressSanitizer and UndefinedBehaviorSanitizer builds. The existing 46 tests also passed in clean builds of the starting commit in those configurations. The local builds used the dependency-free runner.

## Peer protocol

A little-endian 28-byte header carries four-byte magic, one-byte version, one-byte RPC kind, two zero flag bytes, two u32 node IDs, a u64 term, and a u32 payload length. Payloads use explicit integer widths. Vote messages carry log coordinates or a Boolean reply. AppendEntries carries the previous index and term, leader commit index, count, and entries. The response carries the previous probe index, matched index, rejection hint and Boolean status. Vote replies are correlated by peer and term. Append responses use peer, term, and probe coordinates. An independent request ID is not used.

The in-process codec handles bounded batches. The loopback runner sends one entry per datagram and caps the datagram at 4 KiB, below the codec maximum. It validates exact length, source port, destination membership, and payload sizes. Socket I/O is nonblocking and the receive loop has a per-cycle quota. Elections and scheduled probes retry through loss. The local state actor does synchronous durability work and applies at most one entry per cycle, so one filesystem stall can still delay heartbeats. There are no unbounded socket queues or per-peer threads in the runner.
