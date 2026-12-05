#!/usr/bin/env python3
"""Bounded GDB wall-clock stack snapshots of a fake demo (never a real meeting).
This is not CPU sampling: sleeping stacks are expected. Use perfstat.py for CPU.
"""
import argparse
import os
from pathlib import Path
import signal
import subprocess
import time

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--binary', required=True)
p.add_argument('--output', type=Path, required=True)
p.add_argument('--samples', type=int, default=30)
a = p.parse_args()
if not 1 <= a.samples <= 200: p.error('samples must be 1..200')
a.output = a.output.resolve(); a.output.parent.mkdir(parents=True, exist_ok=True)
os.umask(0o077)
env = os.environ.copy()
env.update(OMAROOM_PERF_SCENARIO='gallery', OMAROOM_PERF_EXIT_MS='120000',
           XDG_CONFIG_HOME=str(a.output.parent/'profile-config'), XDG_STATE_HOME=str(a.output.parent/'profile-state'))
with a.output.open('w') as log:
    proc = subprocess.Popen(['gdb', '-q', '--nx', '--args', str(Path(a.binary).resolve()), '--fake', '--auto-join'],
                            stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, env=env, text=True, start_new_session=True)
    try:
        proc.stdin.write('set pagination off\nset confirm off\nset debuginfod enabled off\nrun\n'); proc.stdin.flush()
        time.sleep(3)
        for i in range(a.samples):
            proc.send_signal(signal.SIGINT)
            time.sleep(.08)
            proc.stdin.write(f'echo SAMPLE {i}\\n\nthread apply all bt 10\ncontinue\n'); proc.stdin.flush()
            time.sleep(.113 + (i % 7) * .011)
        proc.send_signal(signal.SIGINT); time.sleep(.1)
        proc.stdin.write('kill\nquit\n'); proc.stdin.flush()
        proc.wait(timeout=10)
    finally:
        if proc.poll() is None: os.killpg(proc.pid, signal.SIGKILL); proc.wait()
print(a.output)
