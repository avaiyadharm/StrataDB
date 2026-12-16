# Persistent cluster identity

For a fresh deployment, generate one nonzero lowercase UUID and pass it to all three replica processes.

```sh
cluster_id=$(python3 -c 'import uuid; print(uuid.uuid4())')
root=$(mktemp -d)
mkdir "$root/1" "$root/2" "$root/3"
./build/stratadb_replica 1 "$root/1" 17431 17432 17433 18431 --cluster-id "$cluster_id"
```

Run the other two processes with their own node ID, directory and TCP client port (18432 or 18433). Keep the UDP peer ports and UUID identical. Retain this configuration across restarts. See [cluster deployment](CLUSTER_DEPLOYMENT.md).

Identified Raft state uses storage format 2. It includes the UUID under the existing state-image checksum, together with the node ID and sorted voter IDs. The fixed membership corresponds to a single configuration generation. The replica database independently binds the UUID and node ID in its durable catalog. This rejects a database transplanted from a different cluster or replica, even when the Raft state file is correct. A matching UUID is also required before a peer datagram can reach the consensus decoder.

The old command line and storage format 1 remain available for existing unscoped clusters. Supplying a UUID to an existing unscoped replica refuses startup. An identified cluster cannot be opened without its UUID. Existing files are never relabelled automatically. The UUID selects a cluster namespace and is not a security credential. Datagrams and client connections remain IPv4 loopback-only and unauthenticated, for trusted local systems.
