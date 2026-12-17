# StrataDB release assessment

**Ready for a local engineering demonstration.** Full release verification remains open. The work here is based on `89f3642fdc5959b4a78ce198c4a2b699ec3718d6` on main. The starting checkout was clean. These changes are local. No commit, push, tag or publication was made.

## Change scope

The starting revision already includes session and transaction history, startup redo metrics, bounded native tree and frame inspection, snapshot cancellation and conservative generation cleanup. This pass preserved the writer policy, redo protocol, on-disk format and replicated state machine. The original 52 tests remain.

The warehouse fixture seeds indexed inventory, collects statistics and checks rollback. The new `studio.warehouse` test verifies exact results and execution paths for lookup, range, aggregation over a hash join and a sequential scan. It also requires a branch root. All four Storage jobs require registration. Studio exposes sample queries only in warehouse mode. Catalog navigation opens an index directly. The narrow layout keeps controls and plan details within the viewport.

## Local evidence

Intel macOS, Apple Clang 21, Python 3.13.2. Local builds used the dependency-free CTest runner. Hosted Storage continues to fetch checksum-pinned GoogleTest.

| Check | Result | CTest wall time |
| --- | ---: | ---: |
| Debug | 53/53 | 52.85 s |
| Release | 53/53 | 31.48 s |
| Debug with ASan and UBSan | 53/53 | 114.32 s |
| Targeted ThreadSanitizer admission, ownership and scheduler inspection | 3/3 | 4.09 s |
| Fresh source-only Release copy | 53/53 | 37.11 s |

The fresh copy included tracked and unignored new source files with no existing build products. It passed `make test dataset JOBS=3`. A wheel built offline installed into a fresh virtual environment and passed the isolated SDK smoke test. `make https` verified credential and certificate rejection, authenticated native SQL, election and replicated persistence across restart. `make demo PORT=0` served all four sample queries and an HTTP count of 2,048.

Connected Chrome exercised the two live environments in the [recording guide](DEMONSTRATION.md). Checks included keyboard submission, malformed and disallowed SQL, empty and truncated results, exact signed 64-bit maximum, plan selection, slots, frame eligibility, scheduler history, large tree navigation, two replayed pages, three replica roles, compacted state, a replicated read and standalone disconnect. At a 390 × 844 viewport, the document width fell from 561 to 375 CSS pixels for 375 available pixels after the layout fix. The gallery contains 14 captures.

## Reproduction and remaining gates

- Use `make test`, `make debug`, `make sanitize`, `make tsan`, `make dataset` and `make https`. See [verification commands](RELEASE_CHECKLIST.md) for the existing local build directories.
- Run `make browser` with Chrome and Python Playwright installed. The isolated Chrome process aborted with SIGABRT during macOS application registration before a DOM appeared. Python Playwright was unavailable locally. The connected walkthrough establishes separate evidence. Interactive HTTPS login still needs a browser check.
- Run `make docker` with access to the Docker daemon. Compose configuration and shell syntax passed. Access to the Docker Desktop socket was denied and workspace policy rejected elevation for a version check. Image execution, UID 10001 access to private mounts, published ports and persistence in both container modes remain unverified. Follow [deployment instructions](LOCAL_DEPLOYMENT.md).
- After explicit authorization, verify Storage and Runtime jobs against the exact published revision. Record the video from the live fixtures. Do not infer hosted success from local results.

## Measurements

The [benchmark report](PORTFOLIO_BENCHMARKS.md) preserves earlier raw measurements including 57.82 µs indexed range versus 3,631.57 µs forced scan on 6,000 rows, and 3.99× higher throughput in a 60-row local four-row batch experiment. The fresh SDK recheck yielded a median of 186.77 µs for typed lookups. Its variability leaves the cause of earlier latency changes unresolved.

## Local file inventory

### Modified (18)

- `.github/workflows/storage.yml`
- `ARCHITECTURE.md`
- `README.md`
- `docs/DEMONSTRATION.md`
- `docs/FINAL_ENGINEERING_REPORT.md`
- `docs/INTERVIEW.md`
- `docs/LOCAL_DEPLOYMENT.md`
- `docs/PORTFOLIO_BENCHMARKS.md`
- `docs/RELEASE_CHECKLIST.md`
- `docs/STUDIO.md`
- `studio/demo.py`
- `studio/server.py`
- `studio/static/index.html`
- `studio/static/studio.css`
- `studio/static/studio.js`
- `tests/CMakeLists.txt`
- `tests/browser_acceptance.py`
- `tests/docker_smoke.sh`

### Added (17)

- `Makefile`
- `benchmarks/results/sdk-recheck-macos.csv`
- `docs/screenshots/admission.jpg`
- `docs/screenshots/catalog.jpg`
- `docs/screenshots/frames.jpg`
- `docs/screenshots/pages.jpg`
- `docs/screenshots/plan.jpg`
- `docs/screenshots/recovery.jpg`
- `docs/screenshots/redo.jpg`
- `docs/screenshots/replicas.jpg`
- `docs/screenshots/sessions.jpg`
- `docs/screenshots/slots.jpg`
- `docs/screenshots/subtree.jpg`
- `docs/screenshots/transactions.jpg`
- `docs/screenshots/tree.jpg`
- `docs/screenshots/warehouse.jpg`
- `studio/commerce.py`

Suggested commit message — `Verify Studio warehouse plans and document live recovery and replica inspection`.
