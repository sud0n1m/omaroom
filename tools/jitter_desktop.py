#!/usr/bin/env python3
"""Run one bounded fake-only jitter reproduction on the real Wayland desktop.

Usage: jitter_desktop.py BINARY NEW_OUTPUT_DIR [basic|threaded]
No live config/meetings. Do not run builds or tests concurrently with measurement.
"""
import argparse
import fcntl
import json
import os
from pathlib import Path
import subprocess
import time

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('binary', type=Path)
parser.add_argument('output', type=Path)
parser.add_argument('loop', choices=['basic', 'threaded'], default='basic', nargs='?')
args = parser.parse_args()
os.umask(0o077)
out = args.output.resolve()
out.mkdir(parents=True, exist_ok=False)
env = os.environ | dict(XDG_RUNTIME_DIR='/run/user/1000', WAYLAND_DISPLAY='wayland-1',
    QT_QPA_PLATFORM='wayland', QT_NO_GLIB='1', GSETTINGS_BACKEND='memory',
    XDG_CONFIG_HOME=str(out/'config'), XDG_STATE_HOME=str(out/'state'),
    QSG_RENDER_LOOP=args.loop, QSG_RHI_BACKEND='vulkan', OMAROOM_GUI_STRESS='1',
    OMAROOM_GUI_TRACE='1', OMAROOM_PERF_SCENARIO='jitter', OMAROOM_FAKE_PATTERN='1',
    OMAROOM_PERF_SIZE='1536x851', OMAROOM_PERF_EXIT_MS='60000')
# Share the build wrapper's lock: another worktree must not start compiling
# halfway through a desktop measurement and turn swap pressure into "jitter".
lock_dir = Path(env['XDG_RUNTIME_DIR'])/'omaroom'
lock_dir.mkdir(exist_ok=True)
build_lock = (lock_dir/'build.lock').open('a')
try:
    fcntl.flock(build_lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
except BlockingIOError:
    print('jitter measurement: waiting for the shared build lock...', flush=True)
    fcntl.flock(build_lock, fcntl.LOCK_EX)
instances = json.loads(subprocess.check_output(['hyprctl', 'instances', '-j'], env=env))
env['HYPRLAND_INSTANCE_SIGNATURE'] = next(i['instance'] for i in instances if i['wl_socket']=='wayland-1')

def hypr(*command):
    return subprocess.check_output(['hyprctl', *command], env=env, text=True)

def memory():
    # System counters only, never command lines or another application's data.
    result = {}
    for name in ['meminfo', 'pressure/memory', 'vmstat']:
        result[name] = Path('/proc', name).read_text()
    return result

before = memory()
with (out/'output.log').open('w') as log:
    child = subprocess.Popen([str(args.binary.resolve()), '--fake', '--auto-join'],
                             env=env, stdout=log, stderr=log)
    def own():
        return [c for c in json.loads(hypr('clients', '-j')) if c['pid']==child.pid]
    try:
        deadline = time.monotonic()+10
        window = []
        while time.monotonic()<deadline:
            window = own()
            if window:
                break
            if child.poll() is not None:
                raise RuntimeError('fake process exited before creating its window')
            time.sleep(.1)
        if not window:
            raise RuntimeError('fake window did not appear')
        address = 'address:'+window[0]['address']
        hypr('dispatch', f'hl.dsp.window.float({{action="set",window="{address}"}})')
        hypr('dispatch', f'hl.dsp.window.fullscreen({{mode="maximized",action="set",window="{address}"}})')
        time.sleep(1)
        (out/'window.json').write_text(json.dumps([
            {k:c[k] for k in ['size', 'floating', 'fullscreen', 'pid', 'monitor']} for c in own()]))
        # Avoid monitor descriptions/serial numbers; only rendering geometry.
        (out/'monitors.json').write_text(json.dumps([
            {k:m[k] for k in ['width', 'height', 'scale', 'refreshRate']} for m in json.loads(hypr('monitors','-j'))]))
        child.wait(timeout=65)
        if child.returncode:
            raise RuntimeError(f'fake process exited {child.returncode}')
    finally:
        if child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=5)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
        deadline = time.monotonic()+3
        while own() and time.monotonic()<deadline:
            time.sleep(.1)
        assert not own(), 'fake window did not close'
        (out/'memory.json').write_text(json.dumps(dict(before=before, after=memory())))
print(f'{args.loop}: exited cleanly; window closed; {out}')
