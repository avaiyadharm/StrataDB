# StrataDB release assessment

## Publication review

At [`9decb52`](https://github.com/avaiyadharm/StrataDB/commit/9decb52140798fa5b27d5646348def42840320fd), [Storage](https://github.com/avaiyadharm/StrataDB/actions/runs/50033686041) passed 53/53 in each of four macOS and Ubuntu configurations with sanitizers on and off. [Runtime](https://github.com/avaiyadharm/StrataDB/actions/runs/50033686051) passed browser and SDK integration plus standalone and replicated Docker checks.

Local main, origin/main and GitHub main matched `9decb52140798fa5b27d5646348def42840320fd` at review time. This commit published the previous eleven-file review. No engine code changed between f444a1f and 9decb52.

- **Fresh archive.** On macOS, `make test` configured and built Release and passed all 53 CTest cases in 34.78 seconds of test time. The local dependency-free runner and hosted checksum-pinned GoogleTest runs are distinct.
- **Live walkthrough.** Both `make demo` and `make demo PORT=0` worked. The dynamic-port instance returned 2,048 products and released its port and temporary data on interruption. The command wrapper returned a nonzero interrupt status. Studio displayed all four expected queries and plans, branch and leaf pages, frames and transaction history. The separate fixture replayed two pages and returned (1, 42) on a quorum-confirmed read.
- **HTTPS.** The disposable supervisor passed credential rejection and authenticated SQL and frame checks at the HTTP protocol level over verified TLS. The browser rejected the self-signed certificate before login. [Interactive verification](LOCAL_DEPLOYMENT.md#interactive-https-check), including browser credential caching, remains open.
- **Public materials.** The [recording guide](DEMONSTRATION.md), [resume and interview notes](INTERVIEW.md) and [release draft](RELEASE_NOTES.md) are prepared. The recording, license choice and publication remain with the author. No release or tag was created.
- **Scope.** The measurements below belong to the earlier archive run. The publication review made documentation changes only. Use workflow badges for future revisions.

## Earlier engineering assessment

Starting and ending HEAD on main was `f444a1f141dd5390bc53f81e4b2045208d292263`. The checkout began clean. The 35 files previously reported as local changes since `89f3642` are in this commit, including the warehouse demo, Studio changes, 14 screenshots and the additional warehouse test. No commit, push, tag or publication was made during the review.

The original benchmark driver aborted in a source archive at `git rev-parse HEAD`. It also always printed “+ local changes” in Git checkouts. The revised driver identifies archives, tolerates an unavailable Git executable and checks working tree status before labelling a checkout. All three portfolio trials completed in the extracted archive after this repair. No database or test logic changed.

### Hosted evidence for f444a1f

| Job | Evidence |
| --- | --- |
| [Storage matrix](https://github.com/avaiyadharm/StrataDB/actions/runs/50020459207) | 53/53 in each of four jobs on macOS and Ubuntu, Debug with sanitizers off and on. All registered studio.warehouse. The workflow fetches SHA-256 pinned GoogleTest and checks required test registration. |
| [Runtime integration](https://github.com/avaiyadharm/StrataDB/actions/runs/50020459047/job/154192311747) | Installed SDK, authenticated HTTPS, credential rejection, election and restart persistence passed. Chrome DOM and Python Playwright suites passed. |
| [Runtime container](https://github.com/avaiyadharm/StrataDB/actions/runs/50020459047/job/154192311096) | Two independent Linux Compose projects reached healthy status before and after restart. Assertions covered UID 10001, private mount readability, loopback publishing, authenticated HTTPS, native SQL, replicated reads from all three members and clean shutdown. |

The Dockerfile sets GID 10001. The probe checks UID and file access directly. The hosted logs show no reported crash. These short tests do not establish long-term resource usage. Invalid credential checks ran in the host supervisor test. Interactive HTTPS login in the browser remains unverified.

### Clean local runs

A temporary `git archive` extraction contained no previous build products. Each configuration used its own build tree on Intel macOS 26.6.2 with Apple Clang 21.0.0 and Python 3.13.2. The local CTest runner required no GoogleTest download. Timings exclude compilation.

| Configuration | Passed | CTest time |
| --- | ---: | ---: |
| Release | 53/53 | 36.20 s |
| Debug | 53/53 | 58.55 s |
| Debug with ASan and UBSan | 53/53 | 117.15 s |
| Targeted ThreadSanitizer | 3/3 | 5.47 s |

These runs include the differential SQL suite, B+ Tree model, admission, transaction and redo recovery, replica elections, retry receipts, snapshot installation, cancellation and follower recovery. ThreadSanitizer scope is limited to session ownership, admission and scheduler inspection.

A locally built wheel passed the isolated installed SDK test. The host HTTPS smoke test passed across restart. The README storage, embedded SQL, remote CLI and SDK examples worked on temporary files and free ports. The warehouse served all four queries over HTTP with exact expected results and plans. The earlier connected Chrome walkthrough and [14 screenshots](DEMONSTRATION.md) are separate from the hosted automation.

### Local failures and limits

- **Failed launch.** Python Playwright 1.56.0 installed in a disposable environment. Chrome still exited with SIGABRT before assertions. Separately, a cached Chromium headless shell failed macOS Mach port registration with permission denied. The hosted browser checks passed. [Browser reproduction](RELEASE_CHECKLIST.md) requires a host that permits isolated browser processes.
- **Blocked locally.** Docker 29.5.2 and Compose 5.1.4 were installed. Compose parsed the configuration. The workspace denied access to the Docker Desktop socket. The [macOS procedure](LOCAL_DEPLOYMENT.md) remains optional for platform-specific mount verification.
- **Scope.** A single exclusive writer, local trusted native protocols, fixed three-member replication and a smaller replicated SQL subset constrain deployment. The cluster and standalone warehouse are separate. Real device power loss, dynamic membership and public multi-host deployment are outside these checks.

### Measurements and deliverables

The [recheck](PORTFOLIO_BENCHMARKS.md) measured 68.11 µs indexed versus 3,833.62 µs forced scan for identical five-row results and 27.009 versus 109.921 rows/s for single and four-row replicated requests. Concurrent builds affected the measurement environment. See the raw evidence for latency variation, buffer behavior and snapshot recovery.
