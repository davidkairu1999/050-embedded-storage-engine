# Learning guide — personal work pending

## Start with the model

This engine stores a sequence of operations, not an in-place table of current
values. A PUT appends a new value for a key. DELETE appends a tombstone, a record
that says the key is no longer live. Opening the database replays the history to
rebuild a bounded in-memory index. Old values remain in the log even after a
replacement or deletion.

A checksum helps detect accidental corruption. It is not authentication: someone
who can modify a record can also recompute its checksum. Length and version
checks are still necessary; a matching checksum cannot make an unsafe length safe.

A successful write call can mean only that the operating system accepted bytes.
The engine's documented success boundary also requires file synchronization.
When an append or synchronization fails, the program may not know which bytes
became visible or durable. It therefore poisons the current handle and requires
close/reopen/revalidation instead of continuing from uncertain cached state.

## Recommended reading order

1. The public header: status codes, ownership, bounds, and handle lifetime.
2. The binary-format tables and invariants in [architecture](architecture.md).
3. The explicit byte readers/writers and checksum implementation.
4. Open/replay: identify every boundary check before an input-dependent read.
5. Append: find the last fallible step before persistence and the exact point
   after which success is reported and the in-memory index changes.
6. The CLI, deterministic reference-model tests, and injected I/O failures.

Read [verification](verification.md) alongside the tests. Distinguish what was
executed on the recorded host from assumptions about other filesystems or disks.

## Prediction exercises

- Trace PUT A=one, PUT B=two, PUT A=three, DELETE B. Predict the live index and
  explain why the file still contains the earlier records.
- A record is fully written but synchronization returns an error. Predict the
  current handle's state. Could a later successful reopen reveal that operation?
- An append writes half a record and then fails. Predict what replay should do
  and explain why silently truncating the tail would violate this project.
- A file is cut exactly after an older complete record. Explain why framing and
  checksums alone cannot prove that a later valid history was removed.
- Two cooperating processes open the same file. Explain which one can mutate it
  and why an advisory lock does not protect against a noncooperating writer.
- Explain why replay checks obsolete records, not just the latest values.

## Debugging exercises

Use a newly generated database in an owned scratch directory. Record its bytes
before and after a successful mutation. Decode one record by hand from the
format table. Flip a checksum-protected byte in a copy and observe rejection
without repair. Repeat with a partial final record.

Run the test-only failure harness to stop a write after a short prefix and to
fail synchronization after a complete record. Follow descriptor cleanup and
poisoned-handle errors in a debugger. Use the deterministic reference model to
compare logical contents after reopen. Do not experiment on unrelated files or
attempt to recover a damaged file by changing the production parser.

## Interview questions

- What is the difference between write completion and the documented durability
  boundary? Why can an error leave an outcome uncertain?
- Why is a poisoned handle safer than silently rolling back the cached index?
- How does an append-only log simplify mutation, and what resource cost grows?
- Why does a tombstone matter during replay?
- What must be validated before trusting a record's key or value length?
- How does a fixed-capacity index avoid allocation failure after synchronization?
- What does a file lock protect? What namespace races remain outside the model?
- Why is a noncryptographic checksum insufficient against intentional tampering?
- Why are simulated write/fsync failures different from a physical power-loss test?

## Reserved independent challenge — unimplemented

Implement offline compaction into a newly and exclusively created database file.
Verify equivalent logical contents and preserve the original on all failures.
Design failure tests before implementing the change. Specify how the new file's
synchronization and publication are handled without overwriting the source.
Compaction is deliberately absent from the current implementation.

Documentation reviewed: **pending**. Personal code walkthrough: **pending**.
Independent change: **pending**. Automated implementation and test execution do
not establish the user's independent learning or personal mastery.
