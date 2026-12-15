# StrataDB page format

The file comprises contiguous 4096-byte pages. Page IDs are unsigned 32-bit physical page numbers. All multibyte fields use little-endian byte order. Page zero is metadata. The file length is authoritative for the page count and must be a positive multiple of the page size.

## Common header

| Offset | Width | Meaning |
| --- | --- | --- |
| 0 | 4 | Magic bytes `SDPG` |
| 4 | 4 | Physical page ID |
| 8 | 2 | Page type, 1 metadata, 2 heap, or 3 free |
| 10 | 2 | Slot count, zero for metadata and free pages |
| 12 | 2 | Payload start, initially 4096 |
| 14 | 2 | Reserved, zero |
| 16 | 4 | FNV-1a integrity checksum of all 4096 bytes, with this field treated as zero |
| 20 | 8 | Reserved for page LSN, currently zero |
| 28 | 4 | Reserved, zero |

Page zero stores ASCII `STRATADB` at offset 32, version 1 as a 32-bit field at offset 40 and page size as a 32-bit field at offset 44. Its remaining bytes and the body of free pages are zero. New disk pages begin zeroed except for their headers.

## Heap slots and record IDs

The directory starts at byte 32 and grows toward the end of the page in 16-byte entries. Packed record payloads occupy the suffix of the page. Compaction moves payload bytes and updates offsets. A record ID consists of a page ID and a zero-based 16-bit slot ID.

| Slot offset | Width | Meaning |
| --- | --- | --- |
| 0 | 1 | State, 0 deleted, 1 live, 2 forwarding, 3 internal relocation |
| 1 | 1 | Reserved, zero |
| 2 | 2 | Payload offset for live and internal slots |
| 4 | 2 | Payload length for live and internal slots |
| 6 | 2 | Target slot for forwarding entries |
| 8 | 4 | Target page for forwarding entries |
| 12 | 4 | Reserved, zero |

Unused fields in each entry are zero. A forwarding entry points directly to one internal slot on a different page. Internal slots are hidden from public lookup and scans and must have exactly one owner. Deleted slots reserve their directory entry for the lifetime of the heap page. The largest payload is 4048 bytes. Empty payloads are supported.

Records are opaque to the heap. The optional typed codec starts with a 16-bit field count and prefixes each field with a one-byte tag. Tags 0 through 5 encode NULL, BOOLEAN (one byte, 0 or 1), INTEGER (4 bytes), BIGINT (8 bytes), DOUBLE (IEEE 754 binary64, 8 bytes) and VARCHAR (4-byte byte count followed by the byte string). Signed integers use two's complement. Decoding rejects invalid tags, malformed fields and trailing bytes.
## Index extension

Data page types 4, 5, and 6 identify index anchors, leaves, and internal nodes. They retain the common page checksum and physical ID. Their slot count is zero and their common payload start is 4096. Offsets in this section are relative to byte 32 of the page. Existing heap-only files retain their exact layout. Older binaries reject the new page types explicitly.

| Anchor offset | Width | Meaning |
| --- | --- | --- |
| 0 | 4 | Magic bytes `SIDX` |
| 4 | 2 | Index format version, currently 1 |
| 6 | 2 | Maximum number of entries or separators per node |
| 8 | 4 | Root page ID |
| 12 | 4052 | Reserved, zero |

| Node offset | Width | Meaning |
| --- | --- | --- |
| 0 | 4 | Magic bytes `SIND` |
| 4 | 4 | Owning anchor page ID |
| 8 | 2 | Entry or separator count |
| 10 | 2 | Reserved, zero |
| 12 | 4 | Next leaf page ID or first internal child page ID |
| 16 | Variable | Ordered array of entries followed by zero padding |

Each leaf entry contains a signed 64-bit key, a 32-bit record page ID, and a 16-bit record slot ID. Each internal entry has the same 14-byte separator followed by the 32-bit right-child ID. A zero next-leaf ID ends the chain. Format version tags describe binary compatibility.

## Relational database files

The relational format keeps 4096-byte pages and the common checksum. Its metadata page has compatibility version 2 at absolute offset 40 and a 32-bit catalog heap owner at offset 48 with value 1. Offsets 52 onward are reserved and zero. Format 1 metadata keeps offsets 48 onward zero. The raw storage API opens format 1. The embedded transactional API opens format 3. Format 2 remains the previous relational format and needs export and reload using compatible software before the transactional API can open its data.

Heap pages use the 32-bit field at absolute offset 28 for a persistent owner. Format 1 heap owners are zero. Format 2 heap owners are positive and non-heap pages have a zero owner field. Offsets 20–27 remain reserved for a page LSN. Compaction and relocation retain each heap page's owner.

Catalog rows use the typed record encoding. The leading fields are a 32-bit kind and a 64-bit positive ID. Table rows (kind 1) append a name and repeated six-field column definitions containing name, type, byte length, nullability, primary-key flag, and unique flag. Column type codes 0 through 4 represent INTEGER, BIGINT, DOUBLE, BOOLEAN, and VARCHAR. Index rows (kind 2) append name, table ID, column name, and index anchor page ID. Retired rows (kind 3) retain only the kind and ID. All IDs fit in the unsigned 32-bit range. ID 1 is reserved for the catalog.

Format 3 retains the relational ownership layout, uses compatibility version 3 at offset 40, and stores a nonzero 16-byte database identifier at offsets 52–67. Offsets 68 onward are zero. The [commit log](WAL_FORMAT.md) validates this identifier before replay. No automatic migration writes to older file formats.
