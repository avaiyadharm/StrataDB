# Shared pages and persistent indexes

`BufferPool` owns a single `DiskManager` and its exclusive file lock. A heap and one or more indexes can share that pool. The heap claims a single logical owner and indexes claim each anchor independently. The heap considers only heap pages during reopen. Index nodes carry their owning anchor's ID. An application using an index must retain its anchor ID across restarts and maintain its heap and index entries together. The future catalog and WAL will handle discovery and atomic coordination.

```mermaid
flowchart TD
    Heap["Heap file"] --> Pool["Shared buffer pool"]
    Index["B+ Tree"] --> Pool
    Pool --> Frames["Pinned frames and page latches"]
    Pool --> Policy["LRU or CLOCK"]
    Pool --> Disk["Disk manager"]
    Disk --> File["Database file"]
```

## Ownership and locking

A disk page snapshot carries an in-memory manager identity and allocation generation. Successful deallocation advances that page's generation before reuse. This rejects old and foreign page snapshots without changing the on-disk heap format. The token covers allocation identity. Direct DiskManager callers serialize their operations and must coordinate competing updates within the same allocation.

The pool's metadata mutex protects the page directory, pins, replacement policy, counters, and calls into the disk manager. A fetch pins a frame before releasing the metadata mutex and acquiring its page latch. Reads take a shared latch and writes take an exclusive latch. Guard destruction releases the latch before unpinning, and a moved-from guard releases nothing. A writer may acquire the metadata mutex while holding its latch to check the disk failure state. A pool operation holding the metadata mutex never waits for a page latch. A buffer guard keeps the pool state and file lock alive even after the owning pool handle is dropped.

Disk I/O is serialized under the metadata mutex. This keeps frame installation, eviction and failed-I/O recovery simple and bounds concurrent disk writes. It can delay unrelated misses. A caller should release a guard before requesting another guard on the same page. Pools with no evictable frame raise an exception. Deletion and explicit page flush reject pinned pages. Whole-pool flush and sync require all guards to be released.

LRU moves touched frames to the front of a recency list. CLOCK rotates a hand and grants an unpinned referenced frame one second chance. Both skip pinned frames and flush dirty pages before replacement. A dirty flag is cleared only after a successful disk write. A write or sync error poisons the disk manager and subsequent page mutations fail. Explicit deletion discards the deleted page's cached content after the free-page write succeeds.

The heap still writes its changed pages through to the file and uses the shared pool for coherent reads. Index writes are buffered and may reach the file on eviction. `flush` and `flush_all` write pages to the file descriptor. `sync` also calls `fsync`. Guard destruction only releases the pin and latch. Call `sync` before closing to establish the documented persistence boundary. File creation synchronizes the file, while directory durability after power loss requires a separate platform-specific protocol. Multi-page operations and combined heap and index changes lack crash atomicity. A failed compound mutation can leave a file that subsequent validation rejects.

## B+ Tree invariants

- Leaves store entries ordered by signed 64-bit key and then by record page and slot. Distinct records can share a key. Inserting an identical pair returns false.
- Internal separators are copies of the minimum entry in the child immediately to their right. Search routes equality to the right child.
- Leaves link to their immediate successor. Point search returns all matching record IDs, the bounds methods return the first matching entry, and `range` uses an inclusive lower and exclusive upper key.
- Overflow splits a node. Deletion first tries redistribution, then merges with a sibling. A root with one internal child contracts. An empty tree keeps one leaf.
- The anchor stores the root and node capacity. Non-root leaves hold at least `ceil(capacity / 2)` entries. Non-root internal nodes hold at least `floor(capacity / 2)` separators.
- The tree mutex serializes operations on one index. Logical page ownership prevents opening two independent tree objects for the same anchor through one pool. The heap and each index have independent logical lifetimes.
- Reopen validates reachability, occupancy, strict ordering, exact separators, equal leaf depths, and the leaf chain. A caller can supply a heap lookup predicate for record-reference validation. Structural validation should run with other index mutations paused. Integer keys are supported. String, floating-point, and nullable keys remain planned.

The implementation reads one node guard at a time. It copies the decoded node before changing relatives, so split and merge sequences can run with a one-frame pool. It uses a coarse tree mutex and recomputes affected separators from child minima, trading extra reads for straightforward invariants.

## Verification

Deterministic tests cover dirty eviction, pinned-frame exhaustion, guard moves, contended same-page writes, short I/O, interrupted syscalls, disk-full and sync failures, stale allocation snapshots, torn pages, interrupted relocation, and randomized decoder inputs. Index tests compare duplicate-heavy operations against an independent ordered reference using seeds 19, 71, and 1729. Fixtures cover shared heaps and multiple indexes, page reuse, root expansion and contraction, process reopen, extreme signed keys, invalid record references, and unreachable nodes.
