#!/usr/bin/env python3
"""Read-only, fail-closed Project 100 publication checks; never prints credentials."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path('/Users/davidnkairu/Developer/Project100')
OWNER = 'davidkairu1999'
NAME = 'David Kairu'
EMAIL = '362967615+davidkairu1999@users.noreply.github.com'


def command(*args, optional=False):
    result = subprocess.run(args, capture_output=True, text=True, timeout=30)
    if result.returncode and not optional:
        raise RuntimeError('Read-only check failed: ' + ' '.join(args[:3]))
    return result.stdout.strip()


def main():
    expected = sys.argv[1]
    local_only = '--before-create' in sys.argv[2:]
    assert re.fullmatch(r'[A-Za-z0-9_.-]+', expected)
    path = Path(command('pwd', '-P')).resolve()
    assert path.is_relative_to(ROOT) and path != ROOT
    assert Path(command('git', 'rev-parse', '--show-toplevel')).resolve() == path
    metadata = Path(command('git', 'rev-parse', '--absolute-git-dir')).resolve()
    assert metadata.is_relative_to(path) and metadata != path
    assert command('gh', 'api', 'user', '--jq', '.login') == OWNER
    for key, wanted in [('user.name', NAME), ('user.email', EMAIL)]:
        assert command('git', 'config', key) == wanted, key
    identities = {}
    for variable in ['GIT_AUTHOR_IDENT', 'GIT_COMMITTER_IDENT']:
        value = command('git', 'var', variable)
        assert value.startswith(f'{NAME} <{EMAIL}> '), variable
        identities[variable] = value.split('>')[0] + '>'
    for key in ['GIT_DIR', 'GIT_WORK_TREE', 'GIT_COMMON_DIR', 'GIT_OBJECT_DIRECTORY',
                'GIT_ALTERNATE_OBJECT_DIRECTORIES', 'GIT_INDEX_FILE']:
        assert key not in os.environ, 'Git environment redirection: ' + key
    config = command('git', 'config', '--get-regexp',
                     r'^(url\..*|remote\..*|branch\..*|push\..*|core\.(worktree|bare))$', optional=True)
    lines = config.splitlines()
    assert not any(line.startswith('url.') for line in lines), 'URL rewrite requires review'
    command('git', 'remote', '-v')  # Inspect raw values internally, never echo credentials.
    remotes = command('git', 'remote').splitlines()
    destinations = {}
    for remote in remotes:
        urls = []
        for flags in [[], ['--push']]:
            urls += command('git', 'remote', 'get-url', *flags, '--all', remote).splitlines()
        for url in urls:
            assert url in [f'https://github.com/{OWNER}/{expected}.git',
                           f'https://github.com/{OWNER}/{expected}',
                           f'git@github.com:{OWNER}/{expected}.git'], 'Unauthorized remote URL'
        destinations[remote] = sorted(set(urls))
    for line in lines:
        key, _, value = line.partition(' ')
        if key.endswith(('.pushremote', '.remote')) or key.lower() == 'remote.pushdefault':
            assert value in remotes, 'Unexpected effective push remote'
        assert not key.endswith('.push'), 'Explicit remote refspec requires review'
    owner = None
    if local_only:
        assert not remotes, 'Expected no remote before creation'
    else:
        assert remotes
        info = json.loads(command('gh', 'api', f'repos/{OWNER}/{expected}'))
        assert info['owner']['login'] == OWNER and info['name'] == expected
        assert not info['private']
        owner = info['owner']['login']
    print(json.dumps({'result': 'PASS', 'account': OWNER, 'path': str(path),
                      'metadata': str(metadata), 'identities': identities,
                      'intended_destination': f'{OWNER}/{expected}',
                      'actual_owner': owner, 'remotes': destinations,
                      'remote_absence_expected': local_only}, indent=2))


if __name__ == '__main__':
    try:
        main()
    except Exception as error:
        print('PREFLIGHT FAILED: ' + str(error), file=sys.stderr)
        sys.exit(1)
