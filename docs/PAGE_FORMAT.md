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
