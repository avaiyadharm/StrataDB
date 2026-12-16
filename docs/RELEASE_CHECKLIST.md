# StrataDB release checklist

Starting revision `2cec6e5`. The project remains experimental. Rows are ordered by dependency. Each acceptance check must run against the supported entry point.

| Priority and subsystem | Current status and evidence | Remaining work, dependency and risk | Acceptance check |
| --- | --- | --- | --- |
| Essential · consensus boundary | Implemented and verified in `engine/src/raft_node.cpp` and `tests/raft_tests.cpp` | Explicit compaction on identified leaders | Exercise election, forward probes and restart with a compacted suffix in `raft.compaction` |
| Essential · receiver staging | Implemented in `engine/src/raft_snapshot.cpp` and `engine/src/database.cpp` | This produces an inactive candidate. Interrupted staging can leave a private generation on disk | Reopen a staged image under the recipient identity, retry the original batch and check the index, row contents and unchanged archive |
| Essential · installation and recovery | Implemented and exercised in `examples/replica.cpp` and `engine/src/raft_file_storage.cpp` | The generation and suffix share one state image. Extend crash coverage to first suffix application and disk exhaustion | Interrupt each publication step and restart twice. Verify identity, receipts, rows, index and monotonic committed progress |
| Essential · peer transfer and live compaction | Live loopback flow verified in `examples/replica.cpp` and `tests/snapshot_install.py` | Injected chunk, acknowledgment and final reply loss pass. Superseded boundaries and prior selected generations are retired. Extend term-change, disk exhaustion, orphan and interrupted cleanup coverage | Stop a follower, compact on the majority, restart, transfer, catch up the suffix, elect a leader and verify further SQL writes across three processes |
| High · physical inspection | Native APIs tested in `engine/src/b_plus_tree.cpp` and `buffer_pool.cpp` | Bounded views reach the SDK and Studio. Browser interaction, large-tree navigation and explicit truncation metadata need verification | Compare physical references, pin counts and real splits with known workloads and validate after reopen |
| High · runtime inspection | Partial in `engine/src/session.cpp`, `redo_log.cpp` and `examples/replica.cpp` | Admission counters, a bounded redo ring and transfer positions are integrated. Per-session details, transaction history and recovery replay telemetry tests remain | Exercise contention, rollback, crash recovery and follower catch-up. Compare events with actual state |
| High · protocol and Studio | Partial in `engine/src/protocol.cpp`, `sdk/python`, `studio/server.py` and `studio/static` | Engine inspectors and selectable plan steps are implemented. Verify accessibility, navigation and stale-state handling in Chrome | Run browser automation against live services including errors, empty results, plan navigation and cluster views |
| High · deployment and security | Dockerfile, compose.yaml, deploy/local.py and optional HTTPS authentication in studio/server.py | Run the container with real mounted credentials and verify persistent volumes. Native services remain local | Test clean startup, rejected credentials, restart persistence and independent replica volumes |
| Release · evidence and presentation | Partial in `benchmarks`, `README.md`, `ARCHITECTURE.md` and `studio/demo.py` | Measure transfer, catch-up and storage costs after integration. Finish branding, diagrams, real screenshots and walkthrough | Reproduce documented setup from a clean checkout and verify all commands and published measurements |
| Scope · multi-host operation | Deferred intentionally | Local three-member configuration remains the supported experiment | Document the trust boundary and supported deployment |

## Local verification on the working tree based on 2cec6e5

With each existing build directory, run `cmake --build BUILD --parallel 4` and `UBSAN_OPTIONS=halt_on_error=1 ctest --test-dir BUILD --output-on-failure`. The dependency-free test runner passed 48/48 in each configuration after the native inspection additions.

| Build directory | Elapsed |
| --- | ---: |
| build-studio-readiness-debug | 40.15 s |
| build-studio-readiness-release | 34.65 s |
| build-studio-readiness-asan | 75.89 s |

The focused rerun with `ctest --test-dir build-studio-readiness-debug -R 'studio\.|replication.install' -V` passed all three tests after the Studio changes. The installation fixture reduced the Raft state file from 420 to 120 bytes, excluding database and archive storage. A single ordinary restart through suffix catch-up took 64.10 ms. This includes process startup and polling. It is a smoke measurement on a tiny dataset. The second run interrupts the receiver immediately before and after state publication and validates restart and replay.

`node --check studio/static/studio.js` passed. The plan view displays ordered native steps, selectable row counts, estimates and raw JSON. The protocol supplies an ordered list without a full operator tree. Run `python3 tests/studio_browser.py build-studio-readiness-debug/stratadb_server` on a Chrome-capable host. Local Chrome exited with SIGABRT before rendering. Browser interaction, screenshots and visual quality remain unverified. Docker reported a missing daemon socket. Hosted CI for this working tree is pending.


## Integration verification based on d59d658

The complete local suite passed 48/48 in Debug (82.47 s), Release (54.01 s), and ASan/UBSan (187.64 s) with the commands above. These runs include the scheduler contention assertion, gateway inspection and redo history checks. The separate snapshot telemetry operation was added subsequently. The focused command is `ctest --test-dir BUILD -R 'replication\.|studio\.' --output-on-failure`.

- `tests/snapshot_install.py` now drops a data packet, an intermediate acknowledgment and a final acknowledgment and checks a second installation. It asserts one selected receiver generation and one leader boundary archive in the ordinary test. Crash orphans and external exports are outside that retention bound.
- `tests/studio_integration.py` checks a maximum signed BIGINT index key against the physical leaf page, slot metadata, counters, scheduler and real redo events. The installed SDK wheel was smoke-tested in an isolated virtual environment against a native server.
- `python3 tests/deployment_smoke.py build-studio-readiness-release` passed on the host. It verifies authenticated HTTPS, 401 responses, one elected leader, three snapshot endpoints and persisted SQL data on restart. `docker compose config -q` passed with the secret path set. The Docker socket was unavailable. See [deployment commands](LOCAL_DEPLOYMENT.md).
- `node --check studio/static/studio.js` passed. The browser test now checks Engine as well. Previous Chrome sandbox failure remains unresolved. The [walkthrough](STUDIO.md) describes the demonstration. Browser evidence and real screenshots are pending.

The release remains experimental. Next verify the container and browser on a capable host, exercise recovery events under forced replay, and finish repeated workload measurements. No hosted results are attributed to this working tree.

The focused replication and Studio rerun after adding operation 8 passed 10/10 in Debug, Release and combined ASan/UBSan builds.

### Release build samples

Local macOS x86-64, Apple Clang, the existing Release build, disposable files. These are single local benchmark runs. The SQL workload uses three native processes on loopback. Historical measurements remain in the benchmarks directory.

```sh
build-studio-readiness-release/tests/stratadb_replication_tests snapshot_benchmark
python3 benchmarks/replicated_sql_bench.py build-studio-readiness-release/stratadb_replica
```

| Snapshot operation, 20 samples, 1,024 rows, 1,544,192 bytes | Median | p95 |
| --- | ---: | ---: |
| Durable export | 14.46 ms | 14.99 ms |
| Envelope and checksum verification | 4.70 ms | 5.38 ms |

| Rows per SQL request | Rows | Requests | Median request latency | Rows/s |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 60 | 60 | 37.829 ms | 26.328 |
| 4 | 60 | 15 | 37.833 ms | 105.601 |

The larger batch amortized the per-request cost over four inserts. The sample does not characterize sustained throughput, concurrent clients or cross-host latency.
