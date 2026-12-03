# Architecture

## Log and index

A database is an append-only sequence of PUT and DELETE records. A PUT replaces
the logical value for its key; DELETE appends a tombstone. Earlier bytes remain
in the file. Opening rebuilds a bounded in-memory index by replaying the complete
history, including records for keys that were later replaced or deleted.

The public header is `include/db.h`. `src/format.c` handles explicit integer
encoding, key validation, CRC32, and the file header. `src/io.c` handles descriptor
walking and bounded I/O. `src/db.c` owns replay, the index, mutation, and handle
lifecycle. `src/main.c` supplies the strict command-line interface.

The engine owns an opaque handle, its descriptor/lock, and a fixed-capacity index.
The engine performs no heap allocation after an append begins. All lengths and quotas are checked
before persistence, so publishing a successfully synchronized mutation into the
index cannot introduce a late allocation failure. The caller must close every
successfully opened handle and must not use it after close. Initialize `Db` with
zero, do not copy a live handle, and do not share one across threads. An already
closed zero handle can be closed again. These contracts do not validate arbitrary
forged C pointers or externally modified private state.

Index entries retain each live key, its latest frame offset, value length, and
sequence; values remain in the file. GET checks the current file size and validates
the indexed frame, key, sequence, and checksum before copying the value. GET does
not replay unrelated old records. LIST and STATS expose the validated cached
state; LIST sorts keys lexicographically. Complete replay happens on open and
before each mutation. Thus the model still requires all external access to obey
the lock. A checksum-correct same-length external value rewrite is not guaranteed
to be detected by GET alone.

GET/LIST require caller-provided buffers. Insufficient capacity returns
`DB_BUFFER` without partially filling them; successful calls return their length
or count. Keys are nonempty ASCII letters, digits, `_`, `-`, and `.`; values are
arbitrary bytes up to the value bound. Empty values are allowed. The CLI limits
values to printable ASCII and prints successful GET values in hexadecimal.

The bounded workload permits simple linear key lookup and complete replay rather
than a more complicated tree or cache protocol. Maximum key length is 64 bytes,
value length 1,024 bytes, live keys 256, historical records 4,096, file size 4 MiB,
and path length 1,024 bytes. These are independent limits; whichever is reached
first prevents a further append without changing the file. Deletion consumes
history and file space rather than reclaiming it. Compaction is absent.

## Version 1 binary format

All multibyte integers are explicitly encoded little-endian. Code combines bytes
rather than casting file bytes to C structures. Offsets below are zero-based.
The file starts with this 32-byte header:

| Offset | Field | Bytes | Required value |
| --- | --- | --- | --- |
| 0 | Magic | 8 | ASCII `P100DB01` |
| 8 | Format version | 4 | 1 |
| 12 | Header size | 4 | 32 |
| 16 | Reserved | 8 | 0 |
| 24 | Reserved | 4 | 0 |
| 28 | Header checksum | 4 | CRC32 of bytes 0 through 27 |

Every record has a 24-byte prefix, its key and optional value, and a four-byte
trailing checksum:

| Record offset | Field | Bytes | Meaning |
| --- | --- | --- | --- |
| 0 | Total frame size | 4 | Prefix + key + value + checksum |
| 4 | Operation | 1 | 1 = PUT, 2 = DELETE |
| 5 | Flags | 1 | 0 |
| 6 | Key length | 2 | Bounded nonempty key |
| 8 | Value length | 4 | Bounded; must be 0 for DELETE |
| 12 | Reserved | 4 | 0 |
| 16 | Sequence | 8 | Starts at 1 and increases by exactly 1 |
| 24 | Key | key length | Key bytes |
| 24 + key length | Value | value length | PUT value bytes; may be empty |
| total frame size - 4 | Checksum | 4 | CRC32 of all preceding bytes in this frame |

Checksums use the reflected CRC32 polynomial `0xedb88320`, initial state
`0xffffffff`, and final XOR `0xffffffff`. Each stored checksum itself uses
little-endian byte order. This is noncryptographic error detection, not a MAC,
signature, or guarantee against deliberate tampering. Checked lengths and
semantic validation remain necessary even when a checksum matches.

Replay requires complete framing, supported version/operation, zero reserved
fields, bounded key/value lengths, consecutive sequences, valid checksums, and
consistent DELETE semantics: a tombstone must refer to a currently live key.
A valid empty PUT value is different from a tombstone. A malformed or partial
record causes rejection of the entire open operation. No record is silently
skipped, and no tail is truncated or repaired.

## Mutation and uncertainty

Before every mutation the engine validates the complete history again. Size,
record count, and a noncryptographic history fingerprint detect unexpected
changes relative to the current handle. The fingerprint includes validated header
and record bytes but excludes the stored checksum fields; hashing complete frames
with their checksums would introduce a CRC-residue blind spot for valid rewrites.
This is consistency checking under a
cooperating single-operator model, not protection against an adversary who can
construct checksum collisions or rewrite a valid file.

```text
open and lock -> validate full history -> usable handle
                                      |
                              prepare/check mutation
                                      |
                              append complete frame
                                      |
                               fsync database file
                                      |
                       update in-memory index -> success
```

Short reads/writes are handled explicitly; reads and writes retry EINTR at most
32 times per I/O helper call. An append error or
any fsync error, including EINTR, produces an uncertain result and poisons the
handle. This conservative fsync policy does not retry an uncertain boundary.
The poisoned handle rejects further operations; close it, reopen, and validate
the file before trying again. Any revalidation failure, including I/O failure, corruption, or an unexpected
valid history change, also poisons the existing handle.

A complete record may be visible on a later successful reopen even when the
original operation returned uncertainty. That is an unacknowledged operation,
not proof that the error was harmless. A partial tail instead makes reopening
fail. The engine never pretends to roll back bytes already accepted by the OS.

## Initialization, locking, and durability

Initialization exclusively creates a new database file and will not replace an
existing path. Its success boundary requires writing and synchronizing the file
header and synchronizing the parent directory. A failed initialization preserves
the newly created evidence rather than deleting or silently repairing it.
Callers must inspect the reported failure and use a fresh path when appropriate.

Normal mutation success is reported only after the complete appended record has
passed the file fsync boundary. Directory synchronization is separately relevant
to the creation of a new directory entry: file fsync alone does not necessarily
persist that entry. See the Linux [fsync documentation](https://man7.org/linux/man-pages/man2/fsync.2.html).

Path components are validated before opening: empty components, `.`/`..`,
trailing/repeated separators, components over 255 bytes, and paths over 1,024 bytes
are rejected. Both relative and absolute paths are accepted. Descriptor-relative
walking opens each supplied parent component as a directory with `O_NOFOLLOW`;
the final file also uses `O_NOFOLLOW`, `O_NONBLOCK`, and `O_CLOEXEC`. Initialization
adds `O_CREAT | O_EXCL` with mode 0600 subject to the caller's umask. The file must
be a bounded regular file with one link and `st_uid == geteuid()`. Even read-only
commands open the database read/write because every handle supports mutation and
holds the same exclusive lock. File aliases through hard links are rejected.

The namespace must remain stable: descriptor traversal does not lock directory
renames, replacements, or moves by a noncooperating process. The program does not
modify parent directories except for creating its explicitly selected new file,
and it never deletes or repairs a database on failure.

The engine uses a cooperating exclusive lock held for the handle lifetime.
`flock` is a BSD API available on the supported Linux/macOS hosts, not a POSIX
standard function. It is advisory on the intended local filesystems: a process
that ignores the lock can still modify a file. The application does not support
concurrent writers, hostile namespace mutation, or network filesystems. See the
Linux [flock documentation](https://man7.org/linux/man-pages/man2/flock.2.html).

Close is attempted once; errors are reported without retrying an ambiguous EINTR.
The handle is released even when close reports failure. The engine does not
promise that every unusual platform close error leaves the descriptor closed.
This avoids reusing a handle whose descriptor lifetime is uncertain. Output errors are distinct from
a persistence failure: failing to print an acknowledgment cannot undo a mutation
that already passed the synchronization boundary.

The contract uses the operating system's fsync result. It is not a claim about
particular disk controllers, firmware, mount options, or physical power-loss
behavior. Fault injection and process-restart tests exercise program decisions
and logical replay; they do not cut power or prove hardware durability.

## Limits of validation

CRC32 can detect many accidental changes but cannot authenticate history. A file
truncated exactly at an older complete record boundary is a valid shorter history;
the format has no external trusted record of the missing suffix. Malformed
history is preserved for inspection, not recovered automatically. No networking,
SQL, production transaction isolation, concurrent writers, or offline compaction
is implemented. Personal code review and independent practice remain pending.
