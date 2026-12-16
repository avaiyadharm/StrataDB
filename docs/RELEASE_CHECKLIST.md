# StrataDB release checklist

Starting revision `2cec6e5`. The project remains experimental. Rows are ordered by dependency. Each acceptance check must run against the supported entry point.

| Priority and subsystem | Current status and evidence | Remaining work, dependency and risk | Acceptance check |
| --- | --- | --- | --- |
| Essential · consensus boundary | Implemented and verified in `engine/src/raft_node.cpp` and `tests/raft_tests.cpp` | Explicit compaction on identified leaders | Exercise election, forward probes and restart with a compacted suffix in `raft.compaction` |
| Essential · receiver staging | Implemented in `engine/src/raft_snapshot.cpp` and `engine/src/database.cpp` | This produces an inactive candidate. Interrupted staging can leave a private generation on disk | Reopen a staged image under the recipient identity, retry the original batch and check the index, row contents and unchanged archive |
| Essential · installation and recovery | Implemented and exercised in `examples/replica.cpp` and `engine/src/raft_file_storage.cpp` | The generation and suffix share one state image. Extend crash coverage to first suffix application and disk exhaustion | Interrupt each publication step and restart twice. Verify identity, receipts, rows, index and monotonic committed progress |
| Essential · peer transfer and live compaction | Live loopback flow verified in `examples/replica.cpp` and `tests/snapshot_install.py` | Exercise packet loss and term changes systematically. Bound total retained generations and add safe cleanup | Stop a follower, compact on the majority, restart, transfer, catch up the suffix, elect a leader and verify further SQL writes across three processes |
| High · physical inspection | Native APIs tested in `engine/src/b_plus_tree.cpp` and `buffer_pool.cpp` | Expose bounded views through relational ownership, protocol, SDK and Studio. Add pagination and consistent truncation indicators | Compare physical references, pin counts and real splits with known workloads and validate after reopen |
| High · runtime inspection | Partial in `engine/src/session.cpp`, `redo_log.cpp` and `examples/replica.cpp` | Add bounded session, redo, recovery and transfer events with sensitive data excluded | Exercise contention, rollback, crash recovery and follower catch-up. Compare events with actual state |
| High · protocol and Studio | Partial in `engine/src/protocol.cpp`, `sdk/python`, `studio/server.py` and `studio/static` | Extend the SDK and gateway after native inspection. Verify the new selectable plan pipeline in Chrome and build the physical inspectors. Avoid stale or invented values | Run browser automation against live services including errors, empty results, plan navigation and cluster views |
| High · deployment and security | Missing container deployment and remote authentication. Current services use loopback | Add isolated volumes, health checks, authenticated gateway and TLS for supported remote access. Prevent accidental public listeners | Test clean startup, rejected credentials, restart persistence and independent replica volumes |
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

Next, exercise transfer cancellation and retention under repeated installs. Connect the native inspection methods to the relational layer, then add bounded wire responses, SDK access, and Studio views. Verify the demo in Chrome before capturing release screenshots.
