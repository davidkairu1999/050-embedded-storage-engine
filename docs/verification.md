# Verification

Local verification ran on 2026-12-02 with Apple Clang 21.0.0
(`clang-2100.3.34.2`), Darwin arm64, and Python 3.10.11. The implementation owner
ran a clean serial sequence of normal/debug builds, tests, separate sanitizers,
coverage, analysis, and the actual demo. Raw outputs and the measured JSON were
reviewed when preparing this report. The release step separately verifies a clean
archive and the exact published commit in Linux CI; those publication results
are recorded in the batch release report, not inferred from local success.

| Command | Observed local result |
| --- | --- |
| `make all` | PASS, strict C17 build |
| `make debug` | PASS, `-O0 -g3` build |
| `make test` | PASS, 13 C cases / 26,144 assertions; 17 CLI methods; no skips |
| `make asan` | PASS, complete C and CLI suite in separate AddressSanitizer build |
| `make ubsan` | PASS, complete suite with undefined behavior recovery disabled |
| `make coverage` | PASS, actual LLVM line/branch coverage |
| `make analyze` | PASS, all four production C files; exit 0, zero diagnostics |
| `make demo` | PASS, actual CRUD/restart/tombstone demonstration |

The assertion count is the recorded local count. Path-component failure sweeps
can produce a different assertion count under another temporary-directory path;
that does not change the 13 named C cases. Normal/debug and all test configurations
use `-Wall -Wextra -Wpedantic -Werror`, `_POSIX_C_SOURCE=200809L`, and the required
Darwin feature definition before forced test headers. Debug was built; the normal
suite runs the normal executable, with additional separately instrumented binaries
for sanitizer and coverage runs.

TSan is not applicable to the single-owner, single-threaded engine. Cooperating
processes are serialized by lifetime advisory locks, which are tested separately.
No fictitious vulnerability audit is claimed for standard-library C dependencies.

## What was tested

The C suite covers known CRC output and independently encoded binary files;
binary/empty CRUD; output buffers; exclusive initialization; arguments and exact
key/value bounds; every file prefix; corruption of superseded history; malformed
headers/frames/sequences; complete replay before mutations; valid external edits;
exact live/history/file quotas; short reads/writes; EINTR; absence of allocation
during append; uncertain append outcomes; file and parent fsync boundaries;
allocation/open/read/lock/close failures; path restrictions; and lifetime locking.

A 300-operation fixed-seed reference model compares logical contents, metadata,
byte counts, and replay after reopen. A separate 60-step executable reference
model uses new CLI processes. The 17 CLI methods also cover independent on-disk
encoding, binary values, tombstones, malformed records with recomputed checksums,
valid record-boundary prefixes versus incomplete tails, corrupt deleted history,
quota rejection without byte changes, separate-process lock contention/release,
read-only scratch preservation, unsafe paths, absent reserved commands, and
output failure after a PUT has already synchronized.

The test-only syscall wrappers exercise allocation, open, pread, write, fsync,
flock, and close failures. Ownership accounting checks descriptor/allocation
balance in the simulated cases. The same-length rewritten-value regression
recomputes a valid record CRC and verifies `DB_CHANGED`, poisoning, and no appended
mutation. The history fingerprint excludes stored CRC fields to avoid the simple
complete-frame CRC-residue blind spot.

Unit processes have a 30-second deadline; CLI subprocess deadlines are at most
8 seconds, with bounded cleanup. These are test hang limits, not guarantees about
real filesystem or hardware latency. Tests use generated owned scratch files,
not unrelated databases or private data.

## Measured coverage

| Production source | Lines | Branch outcomes |
| --- | --- | --- |
| `src/db.c` | 213 / 213 (100.00%) | 200 / 226 (88.50%) |
| `src/format.c` | 46 / 46 (100.00%) | 52 / 56 (92.86%) |
| `src/io.c` | 84 / 84 (100.00%) | 89 / 98 (90.82%) |
| `src/main.c` | 82 / 90 (91.11%) | 115 / 126 (91.27%) |
| Total | 425 / 433 (98.15%) | 456 / 506 (90.12%) |

All 37 measured production functions executed. LLVM profiles combine the unit
harness and real executable; fault wrappers are linked only in test objects and
test sources are excluded from production coverage. Numeric totals are retained
in [verification.json](verification.json). The actual text report and LLVM export
are in `build/coverage/report.txt` and `build/coverage/coverage.json`.
Remaining gaps include uncommon system/CLI failure paths and defensive branches.
Coverage and sanitizer success describe executed paths, not proof that every
possible memory, filesystem, or protocol error has been eliminated.

## Durability evidence and its limits

Actual initialization tests successfully called both file fsync and parent-directory
fsync on owned local macOS temporary directories. Both are mandatory in the code;
there is no silent downgrade when directory synchronization fails. Linux behavior
is established by the matching CI run during release, not by this local record.

Injected tests model partial append, complete append followed by failed fsync,
initialization synchronization failure, and later reopen/replay. They verify
poisoning, uncertainty reporting, preservation of incomplete/corrupt bytes, and
that a complete unacknowledged record can be visible after reopening. Process
restart tests demonstrate logical replay across process lifetimes. These are
simulated crash/failure cases: they do not disconnect power, test controller
caches, or prove physical power-loss durability. The documented acknowledgment
boundary is a complete append followed by a successful operating-system fsync.

## Reproduction and artifacts

Run the commands above in order from the repository root. The Linux workflow
runs normal/debug builds, the unit and executable suite, ASan, UBSan, measured
coverage, static analysis, and the actual demo. No network service is started.
The workflow uploads its coverage text report.

Raw local evidence is retained in ignored `build/release-evidence/` as
`all.log`, `debug.log`, `test.log`, `asan.log`, `ubsan.log`, `coverage.log`,
`analyze.log`, and `demo.log`. The analyzer output file
`build/analysis/output.txt` is empty, consistent with zero diagnostics. Generated
build artifacts are reproducible outputs and are not committed as source.

[demo.txt](demo.txt) captures actual executable output. The demo labels its owned
scratch path symbolically and prints argument tuples; those are driver annotations,
not literal shell commands. Each operation runs in a new process. Final STATS
reports one live key, four historical records, three PUTs, one DELETE, and a
180-byte file, confirming that replacement and deletion retain earlier log bytes.

Personal documentation review, code walkthrough, and independent compaction
practice remain pending.
