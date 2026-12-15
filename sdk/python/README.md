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
