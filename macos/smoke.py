"""Run as an ordinary user against a freshly built orbnetd. No real mesh."""
import json
import os
from pathlib import Path
from subprocess import Popen, PIPE, run
import sys
import tempfile

exe = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as directory:
    home = Path(directory)
    env = dict(os.environ, HOME=directory)
    for i in range(3):
        with Popen([exe, "--no-tun"], env=env, stdin=PIPE, stdout=PIPE, text=True) as p:
            assert not json.loads(p.stdout.readline())["joined"]
            key = home / ".orbnet/node.key"
            assert key.stat().st_mode & 0o077 == 0
            if not i:
                original = key.read_bytes()
            assert key.read_bytes() == original
            assert run([exe], env=env, input=b"", timeout=5).returncode == 3
            out, _ = p.communicate("join invalid\n", timeout=5)
            assert any(json.loads(x)["error"] for x in out.splitlines())
            assert p.returncode == 0
    key.write_bytes(b"invalid")
    assert run([exe], env=env, input=b"", timeout=5).returncode == 4
    assert key.read_bytes() == b"invalid"
print("Member identity, permissions, single instance, invalid invitation and damaged key checks passed")
