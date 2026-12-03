# 050 — Embedded Storage Engine

A bounded C17 persistent key-value database built around an append-only log.
It implements exclusive initialization, PUT, GET, DELETE tombstones, LIST,
STATS, and complete replay after reopening. Explicit binary framing and CRC32
checksums detect malformed records and incomplete tails without rewriting the
original file. This is an educational local engine, not a production database.

## Build and verify

Requirements: Clang or GCC, Make, Python 3.10+ for tests, and a supported local
Linux or macOS filesystem. The program uses standard C/POSIX facilities plus BSD
`flock`; it has no package/runtime dependencies beyond the platform libraries.
LLVM coverage tools matching Clang are required for coverage measurement.
No global installation, elevated privileges, or operating-system changes are needed.

```sh
make all debug
make test
make asan
make ubsan
make coverage
make analyze
make demo
```

`make demo` runs the actual executable against generated owned scratch databases.
Use only explicitly selected owned database files for your own experiments.
The CLI requires a command and a database path for every operation:

```text
storage-engine INIT PATH
storage-engine PUT PATH KEY VALUE
storage-engine GET PATH KEY
storage-engine DELETE PATH KEY
storage-engine LIST PATH
storage-engine STATS PATH
storage-engine --help
```

The built executable is `build/storage-engine`. A new scratch session can be
created without overwriting an existing database:

```sh
mkdir -p build
db_demo_dir=$(mktemp -d "$PWD/build/storage-demo.XXXXXX")
build/storage-engine INIT "$db_demo_dir/example.db"
build/storage-engine PUT "$db_demo_dir/example.db" lesson "append only"
build/storage-engine GET "$db_demo_dir/example.db" lesson
build/storage-engine LIST "$db_demo_dir/example.db"
build/storage-engine STATS "$db_demo_dir/example.db"
build/storage-engine DELETE "$db_demo_dir/example.db" lesson
```

Each CLI command opens and closes its own handle, so separate commands also
exercise replay. GET prints a bounded hexadecimal value rather than treating
stored bytes as a C string. The C API supports binary and empty values; the CLI
accepts printable ASCII values, including an empty quoted argument. Keys contain
1–64 ASCII letters, digits, underscores, hyphens, or periods.

| Exit | Meaning |
| --- | --- |
| 0 | Operation and output succeeded |
| 1 | Storage, limit, lock, allocation, corruption, changed-state, uncertain-persistence, or output error |
| 2 | Invalid command, arguments, path, or output-buffer request |
| 3 | Database path or requested key not found |

An output error or close error after synchronization does not undo a committed
mutation. Read the diagnostic before retrying; a retry can create another log
record even if the logical value stays the same.

## Bounds and persistence contract

| Resource | Limit |
| --- | --- |
| Key | 64 bytes |
| Value | 1,024 bytes |
| Live keys | 256 |
| Historical records | 4,096 |
| Database file | 4 MiB |
| Supplied path | 1,024 bytes |

The file starts with a 32-byte versioned header. Each record has a 24-byte
prefix, key/value bytes, and a trailing CRC32. All multibyte fields use explicit
little-endian encoding. The engine maintains a fixed-capacity in-memory index
and validates the complete history before every mutation.

Initialization refuses an existing path. Its success boundary includes syncing
the new file and its parent directory. Mutation success requires the complete
appended frame and a successful file fsync. If an append or fsync outcome is
uncertain, the handle becomes poisoned: close it, reopen, and revalidate before
continuing. A failed operation can become visible on a later successful replay;
uncertainty must not be interpreted as guaranteed rollback.

No corrupt tail is silently truncated or repaired. Failed initialization preserves
newly created evidence rather than removing it automatically. A cooperating
exclusive lock prevents another cooperating opener from using the same database
at the same time. It does not protect against a writer that ignores the lock or
hostile namespace changes. Use stable owned paths on local filesystems.

## Documentation and limits

Read [architecture and binary format](docs/architecture.md),
[verification](docs/verification.md), [actual demo](docs/demo.txt),
[learning guide](docs/learning-guide.md), and [project report](docs/project-report.md).

CRC32 is not authentication. Record framing cannot detect deletion of an entire
valid suffix without external trusted history. The fsync contract uses the
operating system's reported result; tests simulate failures and restart processes,
not physical power loss. No networking, SQL, concurrent writers, automatic
repair, or compaction is implemented.

The reserved independent challenge is offline compaction into a newly and
exclusively created file while preserving the original on all failures. Personal
documentation review, code walkthrough, and independent change remain pending.
Use **Implemented** after verified publication; **Completed** is not claimed.
