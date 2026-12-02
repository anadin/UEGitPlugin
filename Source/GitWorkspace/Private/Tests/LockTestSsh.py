"""Loopback-only stand-in for ssh in the lock tests; never production.

Git LFS runs it as core.sshCommand: python LockTestSsh.py <dir> [ssh options] <host> <command>. Like GitHub's, the server
it stands for has no git-lfs-transfer, so Git LFS signs in with git-lfs-authenticate and then goes over HTTP to the lock
server named in <dir>/href. Each run's command is logged to <dir>/runs. While <dir>/down exists, it fails the way ssh
does when a server refuses connections.
"""
import json
import sys
from pathlib import Path

root = Path(sys.argv[1])
command = sys.argv[-1]
with (root / 'runs').open('a') as log:
    log.write(command + '\n')
if (root / 'down').exists():
    sys.stderr.write('kex_exchange_identification: Connection closed by remote host\r\nConnection closed by 127.0.0.1 port 22\r\n')
    sys.exit(255)
if command.startswith('git-lfs-authenticate '):
    print(json.dumps({'href': (root / 'href').read_text().strip(), 'header': {}}))
    sys.exit(0)
sys.stderr.write("Invalid command: '%s'\n" % command)
sys.exit(1)
