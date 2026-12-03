"""Actual CLI processes, independent bytes and exclusively owned scratch files."""
from __future__ import annotations

import fcntl
import os
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import unittest

from fixtures import checksum, header, record, rechecksum_header, rechecksum_record


ROOT = Path(__file__).resolve().parents[1]
BINARY = Path(os.environ.get("DB_BIN", ROOT / "build" / "storage-engine")).resolve()


class StorageCLI(unittest.TestCase):
    def setUp(self) -> None:
        self.scratch = tempfile.TemporaryDirectory(prefix="p100-storage-")
        self.addCleanup(self.scratch.cleanup)
        self.cwd = Path(self.scratch.name).resolve()
        self.path = self.cwd / "synthetic.db"

    def invoke(self, command: str, *arguments: str, path: Path | None = None) -> subprocess.CompletedProcess[bytes]:
        return subprocess.run([str(BINARY), command, str(path or self.path), *arguments], cwd=self.cwd,
                              capture_output=True, timeout=8, check=False)

    def ok(self, process: subprocess.CompletedProcess[bytes]) -> bytes:
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(process.stderr, b"")
        return process.stdout

    def error(self, process: subprocess.CompletedProcess[bytes], status: int, name: str) -> None:
        self.assertEqual(process.returncode, status, process.stderr)
        self.assertEqual(process.stdout, b"")
        self.assertIn(f"ERROR\t{name}\n".encode("ascii"), process.stderr)

    def value(self, key: str, expected: bytes) -> None:
        result = self.ok(self.invoke("GET", key))
        self.assertEqual(result, f"VALUE\t{key}\tlength={len(expected)}\thex={expected.hex()}\n".encode("ascii"))

    def stats(self) -> dict[str, int]:
        fields = self.ok(self.invoke("STATS")).decode("ascii").strip().split("\t")
        self.assertEqual(fields[0], "STATS")
        return {key: int(value) for key, value in (field.split("=", 1) for field in fields[1:])}

    def test_initialized_header_and_append_bytes_match_independent_encoder(self) -> None:
        self.assertEqual(checksum(b"123456789"), 0xCBF43926)
        self.assertEqual(self.ok(self.invoke("INIT")), b"OK\tINIT\n")
        expected = header()
        self.assertEqual(self.path.read_bytes(), expected)
        self.assertEqual(self.ok(self.invoke("PUT", "key", "value")), b"OK\tPUT\n")
        expected += record("key", b"value", sequence=1)
        self.assertEqual(self.path.read_bytes(), expected)
        self.ok(self.invoke("PUT", "key", ""))
        expected += record("key", b"", sequence=2)
        self.assertEqual(self.path.read_bytes(), expected)
        self.assertEqual(self.ok(self.invoke("DELETE", "key")), b"OK\tDELETE\n")
        expected += record("key", sequence=3, operation=2)
        self.assertEqual(self.path.read_bytes(), expected)

    def test_crud_restarts_sorted_list_and_stats(self) -> None:
        self.ok(self.invoke("INIT"))
        self.ok(self.invoke("PUT", "z", "one"))
        self.ok(self.invoke("PUT", "a", ""))
        self.ok(self.invoke("PUT", "z", "replacement"))
        self.value("z", b"replacement")
        self.value("a", b"")
        self.assertEqual(self.ok(self.invoke("LIST")),
                         b"KEY\ta\tlength=0\tsequence=2\nKEY\tz\tlength=11\tsequence=3\n")
        stats = self.stats()
        self.assertEqual(stats, {
            "live_entries": 2, "history_records": 3, "put_records": 3, "delete_records": 0,
            "live_key_bytes": 2, "live_value_bytes": 11, "file_bytes": len(self.path.read_bytes()), "next_sequence": 4,
        })
        self.ok(self.invoke("DELETE", "z"))
        self.error(self.invoke("GET", "z"), 3, "NOT_FOUND")
        self.assertEqual(self.stats()["delete_records"], 1)

    def test_independently_encoded_binary_values_empty_and_tombstones(self) -> None:
        binary = b"\x00\xff\x80\x0aA"
        self.path.write_bytes(header() + record("binary", binary, sequence=1)
                              + record("empty", sequence=2)
                              + record("gone", b"old", sequence=3)
                              + record("gone", sequence=4, operation=2))
        self.value("binary", binary)
        self.value("empty", b"")
        self.error(self.invoke("GET", "gone"), 3, "NOT_FOUND")
        self.assertEqual(self.stats()["live_entries"], 2)

    def test_exclusive_initialization_and_missing_deletion_preserve_bytes(self) -> None:
        self.ok(self.invoke("INIT"))
        self.ok(self.invoke("PUT", "key", "original"))
        before = self.path.read_bytes()
        self.error(self.invoke("INIT"), 1, "EXISTS")
        self.assertEqual(self.path.read_bytes(), before)
        self.error(self.invoke("DELETE", "absent"), 3, "NOT_FOUND")
        self.assertEqual(self.path.read_bytes(), before)
        self.error(self.invoke("GET", "absent"), 3, "NOT_FOUND")

    def test_valid_record_boundaries_and_incomplete_tails(self) -> None:
        first = header() + record("key", b"one", sequence=1)
        complete = first + record("key", b"two", sequence=2)
        valid = {len(header()), len(first), len(complete)}
        prefixes = {0, 1, 7, 8, 27, 28, 31, 32, 33, len(first) - 1, len(first),
                    len(first) + 1, len(first) + 23, len(complete) - 1, len(complete)}
        for length in sorted(prefixes):
            with self.subTest(prefix=length):
                data = complete[:length]
                self.path.write_bytes(data)
                result = self.invoke("STATS")
                if length in valid:
                    self.ok(result)
                else:
                    self.error(result, 1, "CORRUPT")
                    self.error(self.invoke("PUT", "new", "x"), 1, "CORRUPT")
                self.assertEqual(self.path.read_bytes(), data)

    def test_corrupt_superseded_and_deleted_history_never_repairs(self) -> None:
        first = record("key", b"old", sequence=1)
        data = bytearray(header() + first + record("key", b"new", sequence=2)
                         + record("key", sequence=3, operation=2))
        data[32 + 24 + 3] ^= 1
        self.path.write_bytes(data)
        for command, args in (("GET", ("key",)), ("STATS", ()), ("LIST", ()),
                              ("PUT", ("new", "x")), ("DELETE", ("key",))):
            with self.subTest(command=command):
                self.error(self.invoke(command, *args), 1, "CORRUPT")
                self.assertEqual(self.path.read_bytes(), bytes(data))

    def test_semantic_corruption_with_correct_checksums(self) -> None:
        variants = []
        for offset in (0, 8, 12, 16, 24):
            data = bytearray(header())
            data[offset] ^= 1
            variants.append(rechecksum_header(bytes(data)))
        for arguments in ({"flags": 1}, {"reserved": 1}, {"operation": 3}, {"sequence": 0}, {"sequence": 2}):
            variants.append(header() + record("key", b"value", **arguments))
        variants += [header() + record("missing", operation=2),
                     header() + record("key", b"x", sequence=1) + record("key", b"x", sequence=2, operation=2),
                     header() + record("key", b"x", sequence=1) + record("key", b"x", sequence=1),
                     header() + record("bad/key", b"x"),
                     header() + record("", b"x"),
                     header() + record("key", b"x" * 1025)]
        frame = bytearray(record("key", b"x"))
        frame[:4] = struct.pack("<I", 0xFFFFFFFF)
        variants.append(header() + rechecksum_record(bytes(frame)))
        for index, data in enumerate(variants):
            with self.subTest(index=index):
                self.path.write_bytes(data)
                self.error(self.invoke("STATS"), 1, "CORRUPT")
                self.assertEqual(self.path.read_bytes(), data)

    def test_exact_key_and_value_bounds_and_invalid_inputs(self) -> None:
        self.ok(self.invoke("INIT"))
        key, value = "k" * 64, "v" * 1024
        self.ok(self.invoke("PUT", key, value))
        self.value(key, value.encode("ascii"))
        before = self.path.read_bytes()
        for invalid_key, invalid_value in (("k" * 65, "x"), ("", "x"), ("bad/key", "x"),
                                           ("white space", "x"), ("key", "v" * 1025),
                                           ("key", "line\nbreak"), ("key", "tab\t"), ("key", "é")):
            with self.subTest(key=invalid_key[:20], value=invalid_value[:20]):
                self.error(self.invoke("PUT", invalid_key, invalid_value), 2, "INVALID")
                self.assertEqual(self.path.read_bytes(), before)

    def test_live_entry_and_history_quotas_preserve_file(self) -> None:
        data = header() + b"".join(record(f"k{i:03}", sequence=i + 1) for i in range(256))
        self.path.write_bytes(data)
        self.assertEqual(self.stats()["live_entries"], 256)
        self.error(self.invoke("PUT", "extra", "x"), 1, "LIMIT")
        self.assertEqual(self.path.read_bytes(), data)
        self.ok(self.invoke("PUT", "k000", "replace"))
        self.ok(self.invoke("DELETE", "k001"))
        self.ok(self.invoke("PUT", "extra", "x"))
        self.assertEqual(self.stats()["live_entries"], 256)
        data = header() + b"".join(record("k", sequence=i + 1) for i in range(4096))
        self.path.write_bytes(data)
        self.assertEqual(self.stats()["history_records"], 4096)
        self.error(self.invoke("PUT", "k", "x"), 1, "LIMIT")
        self.error(self.invoke("DELETE", "k"), 1, "LIMIT")
        self.assertEqual(self.path.read_bytes(), data)

    def test_file_limit_and_excess_replay_history(self) -> None:
        with self.path.open("wb") as stream:
            stream.truncate(4 * 1024 * 1024 + 1)
        before_size = self.path.stat().st_size
        self.error(self.invoke("STATS"), 1, "LIMIT")
        self.error(self.invoke("PUT", "key", "x"), 1, "LIMIT")
        self.assertEqual(self.path.stat().st_size, before_size)
        data = header() + b"".join(record("k", sequence=i + 1) for i in range(4097))
        self.path.write_bytes(data)
        self.error(self.invoke("STATS"), 1, "LIMIT")
        self.assertEqual(self.path.read_bytes(), data)

    def test_separate_process_lock_contention_and_release(self) -> None:
        self.ok(self.invoke("INIT"))
        descriptor = os.open(self.path, os.O_RDWR)
        try:
            fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
            before = self.path.read_bytes()
            self.error(self.invoke("PUT", "key", "blocked"), 1, "BUSY")
            self.error(self.invoke("STATS"), 1, "BUSY")
            self.assertEqual(self.path.read_bytes(), before)
        finally:
            os.close(descriptor)
        self.ok(self.invoke("PUT", "key", "released"))
        self.value("key", b"released")

    def test_symlink_parents_leaf_hardlinks_and_special_files(self) -> None:
        self.ok(self.invoke("INIT"))
        original = self.path.read_bytes()
        leaf = self.cwd / "leaf-link"
        leaf.symlink_to(self.path)
        self.error(self.invoke("STATS", path=leaf), 2, "INVALID")
        self.assertEqual(self.path.read_bytes(), original)
        alias = self.cwd / "parent-link"
        directory = self.cwd / "real-directory"
        directory.mkdir()
        alias.symlink_to(directory, target_is_directory=True)
        self.error(self.invoke("INIT", path=alias / "new.db"), 2, "INVALID")
        self.assertFalse((directory / "new.db").exists())
        hardlink = self.cwd / "hardlink.db"
        os.link(self.path, hardlink)
        self.error(self.invoke("STATS"), 2, "INVALID")
        hardlink.unlink()
        fifo = self.cwd / "owned.fifo"
        os.mkfifo(fifo)
        self.error(self.invoke("STATS", path=fifo), 2, "INVALID")
        result = self.invoke("STATS", path=directory)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(result.stdout, b"")

    def test_read_commands_leave_owned_scratch_unchanged(self) -> None:
        self.ok(self.invoke("INIT"))
        self.ok(self.invoke("PUT", "key", "value"))
        (self.cwd / "unrelated.bin").write_bytes(b"owned sentinel\x00\xff")
        before = {path.name: (path.stat().st_mode, path.stat().st_mtime_ns, path.read_bytes())
                  for path in self.cwd.iterdir()}
        self.value("key", b"value")
        self.ok(self.invoke("LIST"))
        self.stats()
        after = {path.name: (path.stat().st_mode, path.stat().st_mtime_ns, path.read_bytes())
                 for path in self.cwd.iterdir()}
        self.assertEqual(before, after)

    def test_strict_cli_and_reserved_compaction_absent(self) -> None:
        process = subprocess.run([str(BINARY), "--help"], cwd=self.cwd, capture_output=True, timeout=5, check=False)
        self.assertEqual(process.returncode, 0)
        self.assertIn(b"No repair or compaction", process.stdout)
        for args in ([], ["INIT"], ["INIT", str(self.path), "extra"], ["put", str(self.path), "k", "v"],
                     ["COMPACT", str(self.path)], ["REPAIR", str(self.path)], ["--help", "extra"]):
            with self.subTest(args=args):
                result = subprocess.run([str(BINARY), *args], cwd=self.cwd, capture_output=True, timeout=5, check=False)
                self.error(result, 2, "INVALID")
        self.error(self.invoke("GET", "key"), 3, "NOT_FOUND")
        self.assertFalse(self.path.exists())

    def test_closed_stdout_reports_output_error_after_committed_put(self) -> None:
        self.ok(self.invoke("INIT"))
        for arguments in (["--help"], ["PUT", str(self.path), "key", "committed"]):
            with self.subTest(arguments=arguments):
                result = subprocess.run([str(BINARY), *arguments], cwd=self.cwd, capture_output=True,
                                        preexec_fn=lambda: os.close(1), timeout=5, check=False)
                self.error(result, 1, "OUTPUT")
        self.value("key", b"committed")

    def test_broken_output_pipe_does_not_undo_committed_put(self) -> None:
        self.ok(self.invoke("INIT"))
        read_fd, write_fd = os.pipe()
        os.close(read_fd)
        try:
            process = subprocess.Popen([str(BINARY), "PUT", str(self.path), "key", "stored"], cwd=self.cwd,
                                       stdout=write_fd, stderr=subprocess.PIPE)
        finally:
            os.close(write_fd)
        try:
            _, stderr = process.communicate(timeout=5)
            self.assertEqual(process.returncode, 1)
            self.assertIn(b"ERROR\tOUTPUT\n", stderr)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=3)
        self.value("key", b"stored")

    def test_seeded_process_restart_reference_model(self) -> None:
        self.ok(self.invoke("INIT"))
        model: dict[str, tuple[bytes, int]] = {}
        random_source = random.Random(50_100)
        history = puts = deletes = 0
        for step in range(60):
            key = f"k{random_source.randrange(12):02}"
            if random_source.randrange(3) != 0:
                value = "".join(random_source.choice("abcXYZ012 _-.") for _ in range(random_source.randrange(20)))
                self.ok(self.invoke("PUT", key, value))
                history += 1
                puts += 1
                model[key] = (value.encode("ascii"), history)
            else:
                if key in model:
                    self.ok(self.invoke("DELETE", key))
                    history += 1
                    deletes += 1
                    del model[key]
                else:
                    before = self.path.read_bytes()
                    self.error(self.invoke("DELETE", key), 3, "NOT_FOUND")
                    self.assertEqual(self.path.read_bytes(), before)
            if step % 7 == 0:
                expected = "".join(f"KEY\t{key}\tlength={len(value)}\tsequence={sequence}\n"
                                   for key, (value, sequence) in sorted(model.items())).encode("ascii")
                self.assertEqual(self.ok(self.invoke("LIST")), expected)
                for key, (value, _) in model.items():
                    self.value(key, value)
                stats = self.stats()
                self.assertEqual(stats["live_entries"], len(model))
                self.assertEqual(stats["history_records"], history)
                self.assertEqual(stats["put_records"], puts)
                self.assertEqual(stats["delete_records"], deletes)
                self.assertEqual(stats["next_sequence"], history + 1)


if __name__ == "__main__":
    unittest.main()
