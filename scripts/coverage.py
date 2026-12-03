"""Measure LLVM line/branch coverage of actual unit and executable tests."""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess


def run(args, **kwargs):
    return subprocess.run(args, check=True, timeout=120, **kwargs)


def tool(name):
    compiler = subprocess.check_output(['clang', '--version'], text=True)
    match = re.search(r'clang version (\d+)', compiler)
    if match:
        versioned = shutil.which(name + '-' + match.group(1))
        if versioned:
            return versioned
    found = shutil.which(name)
    if found:
        return found
    if shutil.which('xcrun'):
        return subprocess.check_output(['xcrun', '--find', name], text=True).strip()
    raise RuntimeError('Install the LLVM tools matching clang: ' + name)


directory = Path('build/coverage')
directory.mkdir(parents=True, exist_ok=True)
for old in directory.glob('*.profraw'):
    old.unlink()
env = dict(os.environ, LLVM_PROFILE_FILE=str(directory.resolve() / '%m-%p.profraw'))
run(['make', 'CC=clang', 'BUILD=build/coverage',
     'CFLAGS=-std=c17 -O0 -g -Wall -Wextra -Wpedantic -Werror -fprofile-instr-generate -fcoverage-mapping',
     'LDFLAGS=-fprofile-instr-generate', 'test'], env=env)
profiles = sorted(map(str, directory.glob('*.profraw')))
assert profiles, 'No execution profiles produced'
data = str(directory / 'combined.profdata')
run([tool('llvm-profdata'), 'merge', '-sparse', *profiles, '-o', data])
args = [str(directory / 'storage-engine'), '-object', str(directory / 'test_db'),
        '-instr-profile=' + data, '-ignore-filename-regex=tests/']
report = subprocess.check_output([tool('llvm-cov'), 'report', *args], text=True)
print(report)
(directory / 'report.txt').write_text(report)
with (directory / 'coverage.json').open('w') as output:
    run([tool('llvm-cov'), 'export', *args], stdout=output)
raw = json.loads((directory / 'coverage.json').read_text())
print(json.dumps(raw['data'][0]['totals'], indent=2))
