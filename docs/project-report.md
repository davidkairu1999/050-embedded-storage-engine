# Project 050 — Embedded Storage Engine

## Outcome and scope

Local implementation and QA: **PASS**. Repository:
[050-embedded-storage-engine](https://github.com/davidkairu1999/050-embedded-storage-engine).
The release step verifies the final published SHA, matching Linux workflow,
public repository ownership, and clean archive separately. Use **Implemented**
after those checks succeed; **Completed** and personal mastery are not claimed.

This educational C17 engine implements exclusive initialization, PUT, GET, DELETE,
LIST, STATS, and restart replay for an explicitly selected owned database file.
Mutations append framed records; replacements leave old values in the log, and
deletions append tombstones. There is no networking, SQL layer, concurrent-writer
support, repair, or compaction.

## Architecture and engineering decisions

A 32-byte versioned header precedes records with a 24-byte prefix, bounded key and
value, and a trailing noncryptographic CRC32. All integers use explicit
little-endian helpers. Replay validates the complete history, including obsolete
records, before exposing a usable handle. A fixed-capacity index stores live keys,
latest frame offsets, lengths, and sequence numbers.

Before mutation, full replay and a checksum-excluded history fingerprint check
that the handle still describes the current log. The engine prepares the entire
new state before appending, handles short I/O and bounded EINTR retries, and
acknowledges only after successful file fsync. Append or synchronization errors
report uncertainty and poison the handle until close/reopen/revalidation. A valid
unacknowledged record may become visible on reopening; a partial tail is rejected
without truncation or repair.

Initialization uses exclusive creation and requires both file and parent-directory
synchronization. Descriptor-relative no-follow traversal, regular-file/owner/
single-link checks, and a lifetime nonblocking exclusive advisory lock define the
supported cooperating single-operator model. The program preserves file evidence
on failure and distinguishes output failure from a previously committed mutation.

Bounds are key 64 bytes, value 1,024 bytes, 256 live keys, 4,096 historical records,
4 MiB/file, and 1,024-byte paths. These bounds keep parsing, index lookup, memory
ownership, and replay reviewable within a one-day educational project.

## Verified evidence

- 13 C cases, 26,144 local assertions, and 17 executable test methods passed.
  The assertion count can vary with host path-component failure sweeps.
- A 300-operation deterministic reference model and a separate 60-step executable
  restart model verified values, metadata, tombstones, and replay.
- Independent binary encoders checked bytes and CRCs; corruption, incomplete
  tails, semantic errors with valid checksums, exact quotas, and valid external
  rewrites were exercised without silent repair.
- Fault tests covered short reads/writes, EINTR, allocation/open/read/lock/close
  errors, partial writes, and failed file/parent fsync, including poisoned handles
  and complete unacknowledged records.
- Full separate ASan and UBSan suites passed. Clang static analysis of all four
  production C files exited 0 with zero diagnostics.
- LLVM measured 425/433 production lines (98.15%), 456/506 branch outcomes
  (90.12%), and all 37 production functions executed.
- The actual demo used a new process for every command, replaced one value,
  deleted an empty value, and finished with one live key and four historical
  records in a 180-byte append-only file.

See [verification](verification.md), [measured JSON](verification.json),
[architecture and binary format](architecture.md), [actual demo](demo.txt), and
[learning guide](learning-guide.md). Raw local logs remain in ignored
`build/release-evidence/`. TSan is inapplicable to this single-threaded engine;
no standard-library vulnerability audit or performance benchmark is claimed.

## Durability and limitations

Actual file and parent-directory fsync calls passed on the tested macOS local
filesystem. The synchronization contract relies on the operating system's return
value. Injected errors and process restarts are simulated failure tests, not
proof of physical power-loss durability or disk-controller behavior.

CRC32 detects accidental corruption but does not authenticate history. An entire
valid suffix can be removed without leaving a malformed prefix. Advisory locks
require cooperation, and directory renames or valid hostile rewrites are outside
the model. LIST/STATS use cached state; GET validates its indexed frame and size,
while complete replay occurs on open and before mutations. The file grows until
its history/file quota is reached, because compaction is intentionally absent.

## Learning handoff and reserved challenge

Documentation review: pending. Personal walkthrough: pending. Independent change:
pending. Implement offline compaction into a newly and exclusively created database
file, verify equivalent logical contents, and preserve the original on all
failures. This independent challenge remains unimplemented.

## Evidence-based résumé draft

Implemented a bounded C17 append-only key-value engine with versioned binary
records, CRC32 validation, tombstones, restart replay, and an fsync-based
acknowledgment boundary; verified 30 named unit/CLI tests, deterministic reference
models, injected persistence failures, separate ASan/UBSan checks, and measured
98.15% production-line coverage.

This is a draft from verified implementation evidence, not a claim of personal
mastery, production database operation, or independently completed learning.
