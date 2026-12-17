# StrataDB release checklist

Local changes on `89f3642` on main. The release remains open for automated browser, container and hosted verification. The historical records below describe earlier source revisions.

## Local verification

| Requirement | Status | Evidence and remaining limits |
| --- | --- | --- |
| Admission and transaction history | Completed and verified | session.cpp, session_scheduler.hpp, database.cpp. Run inspection.scheduler and sessions.admission. Two active readers, a waiting writer and later reader, commit, rollback and disconnect passed. Only registered sessions have live detail |
| Redo replay | Completed and verified | redo_log.cpp and examples/server.cpp. inspection.replay crashes at durable publication and after a page. Both restart twice with the expected indexed rows. Startup failures report to stderr |
| Snapshot interruption and cancellation | Completed and verified for injected cases | examples/replica.cpp, raft_file_storage.cpp, raft_snapshot.cpp. replication.install, replication.cancel and raft.compaction passed. Both process fixtures also passed three consecutive runs. Actual device exhaustion and power loss remain untested |
| Retention | Completed and verified for owned candidates | snapshot_install.py covers interruption before cleanup, repeated generation swaps, independent exports and unrelated files. Unmarked, partial or ambiguous directories require offline review |
| Large index, slots, frames | Completed and verified through native services | b_plus_tree.cpp, buffer_pool.cpp, database.cpp, runtime_inspection.py. inspection.tree traversed 8,502 keys and checked the 256-node limit, depth, child order, leaf links, extreme keys and frame eligibility. Changing data may shift pagination |
| SDK installation | Completed and verified | sdk/python and tests/sdk_smoke.py. An offline wheel installed into a fresh environment, connected to a live server, and retrieved exact BIGINT values and metadata |
| Studio HTTP and demo | Completed and verified | studio/server.py, studio/demo.py, studio.integration and studio.startup. Catalog, SELECT, plan output, views, read-only enforcement, origin and response checks passed. studio.warehouse verified all four result sets, access paths and a branch root on a disposable source copy |
| Studio browser and screenshots | Live walkthrough passed | Connected Chrome exercised two native fixtures, keyboard submission, plan selection, inspection, mobile layout and disconnect. [14 screenshots](DEMONSTRATION.md). The isolated Chrome launch aborted before DOM creation. Local Python Playwright and interactive HTTPS login remain unverified |
| Deployment security | Completed and verified on host within local scope | studio/server.py, deploy/local.py, tests/deployment_smoke.py and deployment_probe.py. Missing, short and unauthorized credentials rejected, certificate trust checked, authenticated SQL and replicated persistence passed. Native ports remain trusted local services |
| Docker runtime and mounted credentials | Blocked by environment | Docker Desktop socket access denied. Compose configuration and bash syntax passed. tests/docker_smoke.sh awaits Linux runtime. Docker Desktop file sharing permissions remain unverified |
| Final performance evaluation | Completed and verified | benchmarks/portfolio.py ran three trials. See [raw evidence and caveats](PORTFOLIO_BENCHMARKS.md) |
| Clean reproducibility | Completed and verified locally | A fresh source-only copy built and passed all 53 tests, installed the SDK, ran SQL, started Studio and restarted a cluster. No CI dependency download was needed. A separate build with BUILD_TESTING off passed host deployment checks |
| Presentation | Prepared | README, architecture, [recording guide](DEMONSTRATION.md) and [interview notes](INTERVIEW.md). Screenshots captured. Recording remains outstanding |
| Hosted jobs | Implemented but awaiting verification | storage.yml preserves the Ubuntu and macOS matrix. runtime.yml adds integration and container jobs. No final commit or push authorized |
| Multi-host operation | Deferred intentionally | Trusted local networking only. Concurrent writers, MVCC, sharding and dynamic membership are unsupported by design |

### Verification commands

Use the following loop from the repository root after configuring the three build trees. The local Debug, Release and Debug with STRATADB_SANITIZERS=ON directories used the dependency-free CTest runner. The hosted matrix still fetches the pinned GoogleTest archive with its SHA-256 check.

```sh
for kind in debug release asan; do
  b="build-studio-readiness-$kind"
  cmake --build "$b" --parallel 4 || exit 1
  UBSAN_OPTIONS=halt_on_error=1 ctest --test-dir "$b" --output-on-failure --no-tests=error || exit 1
done
cmake -S . -B build-portfolio-tsan -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS=-fsanitize=thread
cmake --build build-portfolio-tsan --parallel 4
ctest --test-dir build-portfolio-tsan -R 'sessions.(admission|ownership)|inspection.scheduler' --output-on-failure --no-tests=error
ctest --test-dir build-studio-readiness-release -R 'replication.(install|cancel)' --repeat until-fail:3 --output-on-failure
python3 tests/deployment_smoke.py build-studio-readiness-release
node --check studio/static/studio.js
STRATADB_SECRETS=/tmp docker compose config -q
bash -n tests/docker_smoke.sh
```

The /tmp placeholder above is for configuration parsing only. Use private credentials for runtime. Browser reproduction on a capable host uses `python3 tests/studio_browser.py build-studio-readiness-release/stratadb_server` and the Playwright command in runtime.yml. See [final results](FINAL_ENGINEERING_REPORT.md).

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
