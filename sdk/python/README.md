# StrataDB Python SDK

Install locally with Python 3.10 or later.

```sh
python3 -m venv .venv
.venv/bin/python -m pip install -e ./sdk/python
```

Use the standalone client against the native SQL server.

```python
from stratadb import connect

with connect(port=7432) as db:
    db.begin(read_only=True)
    for row in db.stream("SELECT * FROM inventory WHERE id >= ?", (1,)):
        print(row)
    db.commit()
```

Parameters are binary typed values. Use `execute` for one statement, `query` for collected SELECT rows, and `stream` or `preview` for bounded browser-style workflows. Closing an active stream closes its underlying session. Python integers preserve signed BIGINT values.

Use the cluster client against opt-in replica TCP endpoints.

```python
from stratadb import ClusterError, UnknownCommitOutcome, connect_cluster

endpoints = [("127.0.0.1", port) for port in (18431, 18432, 18433)]
with connect_cluster(endpoints) as cluster:
    for endpoint in endpoints:
        try:
            print(cluster.status(endpoint))
        except ClusterError as error:
            print(endpoint, error.code)
    # Use the configured endpoint whose status reports leader.
    primary = next(endpoint for endpoint in endpoints
                   if cluster.status(endpoint).role == "leader")
    try:
        print(cluster.mutate(primary, "create", "items"))
        print(cluster.mutate(primary, "insert", "items", 1, "keyboard"))
        print(cluster.read(primary, "items", consistency="quorum"))
    except UnknownCommitOutcome as error:
        print(error.code, "Inspect the outcome before deciding whether to submit again.")
```

The cluster mode supports fixed-schema typed CRUD. It opens one connection per request, validates the endpoint against the configured list, and never resubmits a mutation automatically. A local read may be stale; quorum reads may return unavailable when a fresh barrier cannot be applied. A `NOT_LEADER` response includes a known leader ID when available. Request correlation is per connection and carries no durable deduplication guarantee.

## Clustered SQL

Use a durable client ID and the next sequence number for each batch. Keep an uncertain request's identity and payload unchanged if you retry it.

```python
with connect_cluster(endpoints) as cluster:
    primary = next(endpoint for endpoint in endpoints if cluster.status(endpoint).role == "leader")
    cluster.execute_batch(primary, "inventory-demo", 1, [
        ("CREATE TABLE inventory (id BIGINT PRIMARY KEY, item VARCHAR(80), quantity INTEGER)", ()),
        ("INSERT INTO inventory VALUES (?, ?, ?)", (1, "keyboard", 12)),
    ])
    result = cluster.read_sql(primary, "SELECT * FROM inventory WHERE quantity >= ?", (10,))
    print(result.columns, result.rows, result.replica.index)
```

The SDK opens a separate request for each read or batch. Quorum is the default for SQL reads. The operation limits and failure semantics are documented in [Clustered SQL](../../docs/DISTRIBUTED_SQL.md).

## Inspect a running standalone database

```python
from stratadb import connect

with connect(port=7432) as db:
    for view in ("scheduler", "sessions", "transactions", "redo", "recovery", "buffer", "frames", "pages"):
        print(view, db.inspect(view, offset=0, limit=16))
    for (table,) in db.query("SHOW TABLES"):
        for index in db.query(f"SHOW INDEXES FROM {table}"):
            print(index[0], db.inspect("tree", index=index[0]))
```

Use a server supporting inspection request type 4. See [the protocol](../../docs/NETWORK_PROTOCOL.md#native-inspection) for sampling limits.
