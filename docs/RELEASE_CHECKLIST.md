# StrataDB release checklist

The audited revision is `f444a1f141dd5390bc53f81e4b2045208d292263`. [Storage](https://github.com/avaiyadharm/StrataDB/actions/runs/50020459207) and [Runtime](https://github.com/avaiyadharm/StrataDB/actions/runs/50020459047) passed all six jobs. Hosted results apply to that commit. This local review changes benchmark revision reporting, evidence, documentation and ignore rules. See the [engineering report](FINAL_ENGINEERING_REPORT.md) for local timings.

## Verification by subsystem

| Requirement | Status | Evidence and remaining limits |
| --- | --- | --- |
| Admission and transaction history | Completed and verified | session.cpp, session_scheduler.hpp, database.cpp. Run inspection.scheduler and sessions.admission. Two active readers, a waiting writer and later reader, commit, rollback and disconnect passed. Only registered sessions have live detail |
| Redo replay | Completed and verified | redo_log.cpp and examples/server.cpp. inspection.replay crashes at durable publication and after a page. Both restart twice with the expected indexed rows. Startup failures report to stderr |
| Snapshot interruption and cancellation | Completed and verified for injected cases | examples/replica.cpp, raft_file_storage.cpp, raft_snapshot.cpp. replication.install, replication.cancel and raft.compaction passed. Both process fixtures also passed three consecutive runs. Actual device exhaustion and power loss remain untested |
| Retention | Completed and verified for owned candidates | snapshot_install.py covers interruption before cleanup, repeated generation swaps, independent exports and unrelated files. Unmarked, partial or ambiguous directories require offline review |
| Large index, slots, frames | Completed and verified through native services | b_plus_tree.cpp, buffer_pool.cpp, database.cpp, runtime_inspection.py. inspection.tree traversed 8,502 keys and checked the 256-node limit, depth, child order, leaf links, extreme keys and frame eligibility. Changing data may shift pagination |
| SDK installation | Completed and verified | sdk/python and tests/sdk_smoke.py. An offline wheel installed into a fresh environment, connected to a live server, and retrieved exact BIGINT values and metadata |
| Studio HTTP and demo | Completed and verified | studio/server.py, studio/demo.py, studio.integration and studio.startup. Catalog, SELECT, plan output, views, read-only enforcement, origin and response checks passed. studio.warehouse verified all four result sets, access paths and a branch root on a disposable source copy |
| Studio browser and screenshots | Verified on hosted Ubuntu | Chrome smoke and Playwright passed. [14 captures](DEMONSTRATION.md) from the earlier connected Chrome walkthrough. Local isolated Chrome aborted even with Playwright installed. Interactive HTTPS login remains unverified |
| Deployment security | Completed and verified on host within local scope | studio/server.py, deploy/local.py, tests/deployment_smoke.py and deployment_probe.py. Missing, short and unauthorized credentials rejected, certificate trust checked, authenticated SQL and replicated persistence passed. Native ports remain trusted local services |
| Docker runtime and mounted credentials | Verified on hosted Linux | Both modes passed the UID and mount probes, authenticated queries, restart checks and clean shutdown. Local Docker Desktop socket access denied. [Local reproduction](LOCAL_DEPLOYMENT.md) |
| Final performance evaluation | Completed and verified | benchmarks/portfolio.py ran three trials. See [raw evidence and caveats](PORTFOLIO_BENCHMARKS.md) |
| Clean reproducibility | Completed and verified locally | A fresh source-only copy built and passed all 53 tests, installed the SDK, ran SQL, started Studio and restarted a cluster. No CI dependency download was needed. The hosted container build sets BUILD_TESTING off |
| Presentation | Prepared | README, architecture, [recording guide](DEMONSTRATION.md) and [interview notes](INTERVIEW.md). Screenshots captured. Recording remains outstanding |
| Hosted jobs | Verified at f444a1f | 53/53 in each Storage configuration. Runtime integration and container jobs passed. Local review edits await a future authorized push |
| Multi-host operation | Deferred intentionally | Trusted local networking only. Concurrent writers, MVCC, sharding and dynamic membership are unsupported by design |

## Reproduce locally

Start with a fresh source directory. The default runner needs no GoogleTest download. Hosted Storage fetches the SHA-256 pinned archive.

```sh
make test JOBS=5
make debug JOBS=5
make sanitize JOBS=5
make tsan JOBS=5
make dataset
make https
```

For the isolated browser suites on a Chrome-capable host with Python and Chrome installed, run the following in a new shell.

```sh
python3 -m venv .venv-browser
.venv-browser/bin/python -m pip install playwright
make browser PYTHON=.venv-browser/bin/python
```

For containers, use the [Docker procedure](LOCAL_DEPLOYMENT.md). The browser and container jobs run independently. A passing Compose configuration alone does not establish runtime behavior.

## Publication

- Record the [live walkthrough](DEMONSTRATION.md) using disposable data.
- Review the local diff and raw evidence before committing. Publish only with authorization.
- Check both workflows for the exact new SHA after publication. Preserve failed job logs if a rerun is needed.

Earlier engineering results and command histories remain in Git at `f444a1f:docs/RELEASE_CHECKLIST.md`.
