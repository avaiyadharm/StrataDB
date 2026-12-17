# StrataDB engineering release assessment

**Not ready because essential verification remains incomplete.** The native engine, Python SDK and host deployment passed local checks. A working Chrome session, actual container execution and corresponding hosted CI are still required for the intended release. No screenshots or video have been produced.

Base and ending HEAD are `129725faaf45d2bbd666ff7c9915442e0c642bf6` on main. The initial checkout was clean. All changes are local and unstaged. No push, tag, deployment or publication occurred.

## Changes and evidence

- Added 128-entry transaction history, bounded session snapshots, queue and timing information, startup recovery metrics and SDK views. Statement completion and explicit transaction commitment are separate events.
- Added validated subtree paths and truncation flags, heap slot offsets, free-space boundaries, frame eligibility, Studio navigation, connection refresh and round-trip timing. The plan remains the ordered sequence exposed by the engine.
- Changed automatic retention to require ownership evidence. A deliberately exported archive remains intact across later compactions. Startup can reclaim verified unchanged candidate images. It leaves partial, unmarked or uncertain files for offline review.
- Expanded the three-process fixtures for interrupted staging, archive and metadata publication, cancellation, member restart, interrupted cleanup and redo during the first suffix application. Test-only fault hooks are excluded from the deployment build. No change to the single-writer scheduler policy or commit protocol was required.

| Final local run | Result | Wall time |
| --- | ---: | ---: |
| Debug | 52/52 | 49.49 s |
| Release | 52/52 | 29.86 s |
| Debug with AddressSanitizer and UndefinedBehaviorSanitizer | 52/52 | 108.98 s |
| Targeted ThreadSanitizer ownership, admission and live inspection | 3/3 | 4.29 s |
| Disposable Release source copy | 52/52 | 37.00 s |

The existing 48 tests remain. The four new CTest entries are inspection.scheduler, inspection.tree, inspection.replay and replication.cancel. Recovery tests reopened twice after forced termination, checked indexed rows, confirmed replay once and verified the second open needed no replay. Replica fixtures confirmed convergence and receipt retries across failover. Simulated ENOSPC and process exits cannot establish resilience to every storage device failure. [Verification commands and limits](RELEASE_CHECKLIST.md) document the tested boundary.

## Reproduction

From the repository root with CMake 3.24+, C++20 and Python 3.10+ installed, run the following commands. The clean verification used a temporary copy of files listed by `git ls-files -co --exclude-standard`, preserving the SDK compatibility symlink and excluding existing build trees. It used the local CTest runner. The optional inspection benchmark target was subsequently exercised in the main Release build.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --parallel 4
UBSAN_OPTIONS=halt_on_error=1 ctest --test-dir build --output-on-failure --no-tests=error
python3 studio/demo.py --server build/stratadb_server --port 7410
```

Open http://127.0.0.1:7410 and follow the [demonstration guide](DEMONSTRATION.md). The verified lookup returned Monitor and 12. The grouped hash join returned Cable 42, Display 12, Input 44 and Office 13. Stop the temporary demo before running the deployment smoke test on the same port.

The offline SDK check used preinstalled setuptools and wheel tooling. Run the following in an isolated source copy.

```sh
python3 -m pip wheel --no-deps --no-index --no-build-isolation -w wheels ./sdk/python
python3 -m venv .venv
.venv/bin/python -m pip install --no-index wheels/*.whl
.venv/bin/python -I tests/sdk_smoke.py build/stratadb_server
python3 tests/deployment_smoke.py build
```

The host smoke test succeeded with the clean build and a separate Release build from the Dockerfile's native source inputs with BUILD_TESTING off. The supervisor started standalone SQL and three replicas. A validated HTTPS client read stored data after restart. The test rejected untrusted certificates, missing and incorrect authorization and missing or short credentials. Native SQL, replica TCP and peer UDP remain unauthenticated inside the trusted environment. The [local deployment guide](LOCAL_DEPLOYMENT.md) describes UID 10001 and loopback publication. Docker configuration parsing passed. Docker execution, mount readability, shutdown inside the container and persistence in named volumes await a running daemon.

## Performance and release gates

The final three local trials measured 57.82 µs for the indexed range and 3,631.57 µs for the same forced scan. Four-row replicated requests delivered 109.112 rows/s versus 27.368 with single-row requests in a 60-row loopback workload. Native frame inspection took 10.35 µs. The larger typed SDK lookup sample slowed between measurement sets. See [full results and raw trial logs](PORTFOLIO_BENCHMARKS.md) for timing boundaries and dispersion.

Chrome returned SIGABRT with empty stdout and stderr before DOM verification. No sandbox protections were disabled. Browser UI, layout, keyboard navigation, disconnected states, browser authentication and screenshots are unverified. The hosted Runtime workflow provisions Chrome and Playwright and exercises disposable native services. The Docker job uses separate Compose projects. Workflow YAML parsed locally. Hosted results require a future authorized commit and push. Do not present this tree as production-hardened or publicly deployed.

Suggested commit message — `Verify snapshot recovery and expose bounded session, replay and physical inspection in Studio`

## Working-tree inventory

### Added (14)

- `.github/workflows/runtime.yml`
- `benchmarks/inspection_bench.cpp`
- `benchmarks/portfolio.py`
- `benchmarks/results/portfolio-final-macos.txt`
- `benchmarks/results/portfolio-macos.txt`
- `docs/DEMONSTRATION.md`
- `docs/FINAL_ENGINEERING_REPORT.md`
- `docs/INTERVIEW.md`
- `docs/PORTFOLIO_BENCHMARKS.md`
- `tests/browser_acceptance.py`
- `tests/deployment_probe.py`
- `tests/docker_smoke.sh`
- `tests/runtime_inspection.py`
- `tests/sdk_smoke.py`

### Modified (37)

- `.dockerignore`
- `.github/workflows/storage.yml`
- `.gitignore`
- `ARCHITECTURE.md`
- `CMakeLists.txt`
- `README.md`
- `docs/LOCAL_DEPLOYMENT.md`
- `docs/NETWORK_PROTOCOL.md`
- `docs/RAFT_SNAPSHOTS.md`
- `docs/RELEASE_CHECKLIST.md`
- `docs/STUDIO.md`
- `engine/include/stratadb/buffer/buffer_pool.hpp`
- `engine/include/stratadb/index/b_plus_tree.hpp`
- `engine/include/stratadb/storage/disk_manager.hpp`
- `engine/include/stratadb/storage/page.hpp`
- `engine/src/b_plus_tree.cpp`
- `engine/src/buffer_pool.cpp`
- `engine/src/database.cpp`
- `engine/src/page.cpp`
- `engine/src/raft_file_storage.cpp`
- `engine/src/raft_snapshot.cpp`
- `engine/src/redo_log.cpp`
- `engine/src/session.cpp`
- `engine/src/session_scheduler.hpp`
- `examples/replica.cpp`
- `examples/server.cpp`
- `sdk/python/README.md`
- `sdk/python/src/stratadb/standalone.py`
- `studio/demo.py`
- `studio/static/index.html`
- `studio/static/studio.css`
- `studio/static/studio.js`
- `tests/CMakeLists.txt`
- `tests/deployment_smoke.py`
- `tests/raft_tests.cpp`
- `tests/snapshot_install.py`
- `tests/studio_integration.py`
