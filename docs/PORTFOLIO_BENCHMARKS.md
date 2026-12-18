# Local Release measurements

[Final trial output](../benchmarks/results/portfolio-final-macos.txt) · [Earlier trial output](../benchmarks/results/portfolio-macos.txt) · [Workload driver](../benchmarks/portfolio.py) · [Historical measurements](BENCHMARKS.md)

These are short, single-client runs on an Intel x86-64 MacBook Pro, macOS 26.6.2, Apple Clang 21, C++20 Release and Python 3.13.2. The base revision was `129725f` with local inspection, retention and telemetry changes. The final set includes the updated failure fixtures and a separate in-process microbenchmark. The CPU model was unavailable to the process. The host was shared with other work. Each trial created disposable data with normal synchronous commits. Replication used three independent native processes on IPv4 loopback. No network emulator or external client was involved.

```sh
cmake -S . -B build-perf -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DSTRATADB_BUILD_BENCHMARKS=ON
cmake --build build-perf --parallel 4
python3 -u benchmarks/portfolio.py build-perf
```

## Query execution

Results below are medians across three trials. For repeated requests the table shows the median of the three per-trial medians. Times include only the work measured by each named driver. The drivers verify row counts or values.

| Workload | Local result | Comparison |
| --- | ---: | --- |
| Selective range plus residual predicate on 6,000 rows, 101 queries per path per trial | 57.82 µs indexed | 3,631.57 µs forced scan. Both return five rows. The index visits 21 records versus 6,000 |
| Join 12,000 rows to 250 labels | 68.20 ms hash | 1,306.99 ms nested loop. Both return a count of 250 |
| Read 12,000 rows with 1 KiB payloads | 67.67 ms streamed | 82.31 ms collected |
| Peak process RSS during the read | 1,970,176 bytes streamed | 21,970,944 bytes collected. Includes the process and runtime |
| 100 durable updates over TCP | 159.42 ms autocommit | 14.68 ms inside one explicit transaction. Only the batch commits as a unit |

The selective access path reduced median time by about 63× for this predicate. The optimizer also selected a sequential scan for a broad predicate. The data does not predict the crossover point for other distributions.

## Client and inspection costs

| Request | Repetitions per trial | Median | Median of trial p95s |
| --- | ---: | ---: | ---: |
| Native C++ lookup on one row | 501 | 14.82 µs | 15.13 µs |
| Native C++ frame inspection | 501 | 10.35 µs | 10.93 µs |
| Typed SDK lookup on 1,000 rows | 200 | 209.16 µs | 340.05 µs |
| SDK stream of 1,000 IDs | 30 | 18.62 ms | 25.25 ms |
| SDK lookup on one row | 100 | 115.63 µs | 178.51 µs |
| Native frame inspection through SDK, up to 32 frames | 100 | 966.19 µs | 1,137.32 µs |
| Same one-row lookup through Studio HTTP | 100 | 1,578.90 µs | 7,715.63 µs |

The native operations each receive a warm-up. The SDK reused an open connection. Studio opened a native session and read-only transaction per request. Its median includes HTTP, JSON, TCP and scheduling. Compare these as end-to-end paths. They differ in result delivery, protocol overhead and connection setup. The raw file includes request rates. The 30-sample tail is especially sensitive to scheduling.

## Replication and recovery

| Measurement | Median across three trials | Notes |
| --- | ---: | --- |
| One row per durable request | 27.368 rows/s | 60 requests, median request 36.386 ms |
| Four rows per durable request | 109.112 rows/s | 15 requests, median request 36.527 ms |
| Snapshot capture | 9.23 ms | 1,024 indexed rows, 1,544,192 database bytes, 20 samples per trial, median p95 9.99 ms |
| Archive verification | 2.82 ms | Same images, median p95 3.14 ms |
| Leader compaction including export | 3.44 ms | Small install fixture. Consensus state shrank from 420 to 120 bytes |
| Receiver transfer | 67.47 ms | First accepted chunk to complete image, including intermediate reply loss |
| Receiver installation | 7.84 ms | Staging, rebinding, archive creation, state publication and owner swap |
| Follower restart to applied suffix | 186.60 ms | Includes process startup, injected packet loss, retransmission and polling |
| Database and archive logical bytes across members | 159,912 | Two-row fixture after catch-up. Excludes consensus metadata and hard-link aliases |

Four-row batches delivered 3.99× the row rate with similar request latency. The slowest final batch trial delivered 109.110 rows/s. Compared with the earlier local trials the 1,000-row typed lookup median increased from 139.71 to 209.16 µs, despite the faster in-process range query. This is a regression in the observed sample and needs isolated profiling before drawing causal conclusions. Earlier single runs measured 26.328 and 105.601 rows/s, with 14.46 ms capture and 4.70 ms verification. Run-to-run variability and scheduling prevent attributing differences to a code change. The prior 64.10 ms catch-up smoke sample used different fault conditions. The separately labelled crash fixture includes deliberately retained test files and restarts from an already published generation. Its byte counts and recovery times are unsuitable for ordinary transfer comparisons. These samples measure neither sustained capacity nor performance over a wide-area network.

## SDK latency recheck

Run `python3 benchmarks/network_bench.py build-release/stratadb_server` after `make build`. The [additional local sample](../benchmarks/results/sdk-recheck-macos.csv) covers three trials of 200 typed lookups and 30 streamed scans per trial. Lookup medians were 300.95, 151.06 and 186.77 µs. The median of trial p95 values was 326.88 µs. A complete 1,000-row scan took 19.61 ms at the median of trial medians.

The 186.77 µs lookup median lies between the earlier 139.71 and 209.16 µs samples. A single trial varied enough to span that difference. The client measurement includes scheduling, loopback transport and result decoding. Assigning the change to the engine or SDK would require alternating builds under controlled load with separate client and server timings.

## Source archive recheck at f444a1f

The recheck used the f444a1f engine and was published in 9decb52. The later publication review reused the evidence without rerunning benchmarks. Earlier measurements above remain separate.

Using the displayed medians, the sequential-to-index latency ratios were 30.01× for point lookup and 56.29× for the range. Hash join reduced elapsed time by 94.39% (17.84× ratio). Four-row batches increased row throughput by approximately 307% (4.07×). Snapshot creation and verification are different operations, so no speedup is inferred between them.

[Raw output including storage counters](../benchmarks/results/release-f444a1f-macos.txt) · [Storage trace and lookup method](BENCHMARKS.md)

A fresh source archive used the same Intel x86-64 MacBook Pro, macOS 26.6.2, Apple Clang 21.0.0, C++20 Release and Python 3.13.2. The only driver change was revision reporting for archives without Git metadata. Regression builds and tests shared the machine during this run. Use these results for reproducibility checks. The timing differences from the earlier run cannot be attributed to engine changes.

Run `make benchmark`, then repeat `build-release/storage_bench 5000` three times. The table takes the median of three trial values, using each trial's p50 for repeated latency samples.

| Workload per trial | Result |
| --- | ---: |
| 128 point searches on 5,000 records, B+ Tree and heap scan | 24.74 µs and 742.45 µs |
| 101 range queries per path on 6,000 records, index and forced scan | 68.11 µs and 3,833.62 µs |
| 5,000 accesses over 256 pages with 32 frames, LRU and CLOCK hit rates | 71.52% and 67.00% |
| 200 typed TCP lookups on 1,000 rows | 327.58 µs |
| 12,000 rows joined to 250 labels, hash and nested loop | 78.92 ms and 1,407.60 ms |
| 60 replicated rows, individual writes and four-row batches | 27.009 and 109.921 rows/s |
| 20 snapshot samples on 1,024 rows, capture and verification | 9.38 ms and 2.97 ms |
| Two-row follower fixture, receiver transfer and installation | 67.09 ms and 7.87 ms |
| Follower restart to applied suffix, ordinary run including injected packet loss | 178.97 ms |

Both range paths returned five rows. The index examined 21 candidates and the scan examined all 6,000. Both cache policies flushed 500 dirty pages in every trial. The three SDK lookup p95 values were 417.80, 585.90 and 1,555.64 µs. Scheduling and concurrent work remain possible contributors to the spread. This run cannot isolate a cause.
