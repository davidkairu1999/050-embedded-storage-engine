"""Run Clang static analysis and fail on either diagnostics or compiler errors."""
from pathlib import Path
import subprocess

output = Path('build/analysis')
output.mkdir(parents=True, exist_ok=True)
result = subprocess.run(
    ['clang', '--analyze', '-std=c17', '-Wall', '-Wextra', '-Wpedantic', '-Werror',
     '-D_POSIX_C_SOURCE=200809L', '-D_DARWIN_C_SOURCE', '-Iinclude',
     'src/main.c', 'src/db.c', 'src/io.c', 'src/format.c',
     '-Xanalyzer', '-analyzer-output=text'],
    text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=90)
(output / 'output.txt').write_text(result.stdout)
if result.returncode or result.stdout.strip():
    print(result.stdout, end='')
    raise SystemExit(1)
print('Clang static analysis: PASS; four production files; zero diagnostics')
