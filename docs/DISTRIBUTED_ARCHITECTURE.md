# Replicated StrataDB

StrataDB can run three independent, durable replicas on one host. Each replica owns a Raft state file and a relational database. The Raft state file orders logical commands. The relational database retains its own physical redo log, transaction overlay, heap, catalog, and B+ Tree indexes. The standalone SQL server and its clients use the existing path.

```mermaid
flowchart TD
    Control["Local operator input"] --> Leader["Replica process"]
    Leader <-->|Loopback peer RPC| FollowerA["Replica process"]
    Leader <-->|Loopback peer RPC| FollowerB["Replica process"]
    FollowerA <-->|Loopback peer RPC| FollowerB
    Leader --> Files["Local Raft state and database"]
```

Every replica uses the same three voter IDs and a distinct data directory. Membership is fixed. Peer messages use IPv4 loopback datagrams and a separate versioned codec. The operator uses the replica's standard input and output for the supported logical writes, status, and local inspection. The existing remote SQL interface remains available. Each replica can also expose an independent [structured TCP client endpoint](REPLICA_CLIENT_PROTOCOL.md) for typed mutations, status, and reads.

## Applying replicated data

The versioned command encoding carries a typed operation, validated table name, signed key, and value. The supported operations create a table with `id BIGINT PRIMARY KEY` and `value VARCHAR(1024) NOT NULL`, insert a row, update its value by primary key, or delete it by primary key. An operation against a missing table or row, a duplicate CREATE, and a duplicate INSERT key have documented no-change results as applicable. The legacy typed API keeps these fixed-schema operations. The separate [clustered SQL API](DISTRIBUTED_SQL.md) supports restricted schemas, atomic batches with durable receipts, and read-only SELECT. Interactive distributed transactions remain unsupported.

The leader first persists a command locally. A current-term entry becomes committed only when a majority's durable logs include it. Application occurs strictly in order. The database mutation and its applied index share a single existing StrataDB transaction. Barriers and no-change operations also advance this index. A local process can report `COMMITTED` only after its Raft majority condition and local durable database application have both completed.

```mermaid
flowchart TD
    Append["Persist Raft entry"] --> Replicate["Persist on a majority"]
    Replicate --> Apply["Apply mutation and catalog index"]
    Apply --> Commit["Commit local redo"]
    Commit --> Reply["Report outcome"]
```

When a replica opens its database, local redo recovery runs first. The replica checks that its durable application index does not exceed its local Raft log. A restarted Raft node relearns its commit index through an elected leader. The application callback skips entries at or below the durable index, so replay after a successful local commit does not repeat the mutation. The data directory is a unit of recovery. Keep its Raft and relational files together, and use the replica process as the only writer of its database. The new application marker is a relational catalog record that older binaries do not recognize.

## Consistency and failure model

The implementation assumes cooperating nodes, exclusive local files, and a filesystem that provides the documented rename and synchronization guarantees. A majority can elect a leader and continue after one process stops. The harness tests missed, duplicated, delayed, and reordered messages, temporary partitions, conflicting uncommitted suffixes, and restarts. A minority can durably append a tentative command but cannot report it as committed without a majority. This model provides no Byzantine or arbitrary device-failure guarantees.

`PENDING` means an indexed entry was appended locally. `NOT_LEADER` means this node did not accept the proposal. `UNKNOWN` means a previously accepted request lost its leadership context before acknowledgment. A disconnect after `PENDING` also leaves the outcome unknown. The legacy API has no durable receipt. Clustered SQL batches additionally support durable client identities and request sequences. Do not automatically retry an uncertain mutation.

`rows` inspects a bounded local snapshot and may be stale even if the node believes it is the leader. The structured TCP endpoint also offers quorum reads. A read submits a fresh current-term barrier and waits for majority commitment and local application. Local reads remain explicitly stale-capable. The client and operator interfaces are for trusted local use and the peer protocol has no encryption or cryptographic authentication. The loopback service is for trusted local experiments. It uses the single-writer database path and cannot serve untrusted or multi-host deployments.
