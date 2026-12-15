# Commit log format and recovery

A transaction has one immutable redo segment. The staging name is created exclusively in the database directory. The segment becomes committed for recovery when its complete content is synchronized and it is published under `DATABASE.wal`. The commit operation synchronizes the directory before modifying the database. The staging name and published name can briefly refer to the same inode. Recovery ignores staging names. A process that dies before publication can leave an unused staging file.

All integers are little-endian. The published file consists of a 72-byte header, sorted page records, and an 8-byte checksum.

| Offset | Width | Meaning |
| --- | ---: | --- |
| 0 | 8 | Magic bytes `SDTREDO1` |
| 8 | 8 | Log format version, currently 1 |
| 16 | 8 | File device number |
| 24 | 8 | File inode number |
| 32 | 8 | Page count before the transaction |
| 40 | 8 | Final page count |
| 48 | 4 | Number of physical page after-images |
| 52 | 4 | Reserved zero |
| 56 | 16 | Persistent database identifier from the metadata page |

Each record is a 4-byte page ID followed by the 4096-byte page image with its normal page checksum. Metadata page zero is immutable during a transaction and does not appear in the log. The final 8 bytes are FNV-1a-64 over all preceding bytes. There can be at most 16,384 changed pages per transaction. The log records all appended page IDs without gaps. Existing IDs may be replaced by free-page images or reallocated page images.

The database holds an exclusive lock throughout recovery. It validates identity, file size, log length, format, checksum, page structure, page order, and allocation coverage before replaying any page. A malformed published file blocks open and is kept for inspection. Publishing is an atomic link operation, so an incomplete staging file is distinct from a damaged committed log. If the process dies during checkpoint or recovery, startup repeats the same physical writes. The log is unlinked only after synchronizing the database. The directory is synchronized again before commit returns.

Each complete segment represents one transaction, so the design has no in-segment transaction IDs, undo records, or page LSNs. Every commit includes a full checkpoint of that transaction. This synchronous design favors simple recovery over throughput.
