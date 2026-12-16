# Clustered SQL and request receipts

The replica TCP interface accepts one bounded batch of deterministic SQL writes. The leader parses statements and binds literal parameters with the existing SQL parser. It stores typed logical operations in Raft. Followers apply those operations through the native relational database. They receive neither SQL text nor physical page identifiers.

| Statement | Supported form |
| --- | --- |
| CREATE TABLE | Up to 16 columns using existing types and constraints, with at most 2,048 total declared VARCHAR bytes |
| INSERT | One positional VALUES row per statement, with literals or bound parameters |
| UPDATE | One literal or parameter assignment and `WHERE primary_key = literal_or_parameter` |
| DELETE | `WHERE primary_key = literal_or_parameter` |
| CREATE INDEX, DROP INDEX | Existing integer index rules |
| DROP TABLE | Existing catalog and storage rules |
| SELECT | A separate local or quorum read request supporting existing SELECT syntax and typed parameters |

UPDATE and DELETE require an actual INTEGER or BIGINT primary key. Matching no rows is a successful no-op. Constraint violations and invalid schemas reject the entire batch. An application failure such as a disk error stops the replica rather than advancing its applied index. Interactive transactions and read-dependent mutation expressions are not supported through this interface. The standalone SQL dialect is unchanged.

A batch contains 1–8 ordered statements. The TCP request is at most 2,048 bytes, and the canonical batch is at most 1,800 bytes. The durable payload uses the existing typed record codec. Its fields are a signed format tag (2), client ID, sequence number, and one byte-string field per canonical operation. Each operation is a typed record with a fixed opcode, table or index name, and typed arguments. Existing fixed-schema commands retain their earlier format. Upgrade every replica process before issuing the new batch commands. Older binaries cannot open database catalogs containing the new receipt or identity records.

## Durable retries

Generate a stable client ID, for example a lowercase UUID, and keep the ID and latest outstanding request in durable client state. Begin the sequence at one and serialize requests per client. An accepted logical failure consumes that sequence. A pre-proposal rejection has index zero and consumes nothing.

- An identical retry of the latest request returns the retained success or rejection. It may append another log entry but never re-applies the batch.
- A different canonical payload for that same sequence is rejected as `IDENTITY_CONFLICT`.
- A lower sequence is rejected as `STALE_REQUEST`. The earlier result is outside the retained window.
- A skipped sequence is rejected as `SEQUENCE_GAP`.
- A replica retains one receipt each for up to 128 distinct client IDs. Entries are not evicted, so exhausted client capacity cannot make an old identity executable again.

The receipt contains the original applied log index, canonical payload, and result. Successful mutations, the receipt, and the new applied index commit in one local durable transaction. On logical rejection, the database rolls back the mutation transaction before committing a rejection receipt and applied index. An identical retry reply carries the new log entry's index. The original index remains in the receipt. The SDK never retries automatically. After an unknown outcome, resubmit only the same idempotent request identity and canonical batch.

Clustered SELECT returns the responding node, term, durable applied index, selected consistency mode, schema column names, at most 64 rows, and a truncation flag. Local inspection may be stale. A quorum read waits for a fresh current-term Raft barrier to commit and apply, with no downgrade to local inspection. SELECT uses the existing engine execution and memory controls. Execution shares the replica loop and can delay servicing other requests while it runs.

[Replica wire protocol](REPLICA_CLIENT_PROTOCOL.md) · [Python SDK](../sdk/python/README.md)
