"""Capture only actual CLI output from a bounded owned temporary database."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
binary = Path(os.environ.get("DB_BIN", root / "build" / "storage-engine")).resolve()
with tempfile.TemporaryDirectory(prefix="p100-storage-demo-") as temporary:
    cwd = Path(temporary).resolve()
    database = cwd / "synthetic.db"
    commands = [("INIT", ()), ("PUT", ("alpha", "first")), ("PUT", ("empty", "")),
                ("PUT", ("alpha", "replacement")), ("GET", ("alpha",)), ("LIST", ()),
                ("DELETE", ("empty",)), ("STATS", ())]
    for command, arguments in commands:
        print(f"$ storage-engine {command} <owned-scratch-db>" + (" " + repr(arguments) if arguments else ""))
        result = subprocess.run([str(binary), command, str(database), *arguments], cwd=cwd,
                                capture_output=True, text=True, timeout=8, check=True)
        if result.stderr:
            raise SystemExit(result.stderr)
        print(result.stdout, end="")
    print("Each command ran in a new process; the final reads replayed the append-only history.")
