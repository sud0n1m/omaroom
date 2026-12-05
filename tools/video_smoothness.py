#!/usr/bin/env python3
"""Bounded pattern probe. Live mode requires an already-joined Omaroom with
OMAROOM_DECODE_PATTERN=1. Never starts a host or launches the live UI.
Guest passcode comes from OMAROOM_TEST_PASSCODE; child output stays private.
"""
import argparse
import json
import os
import re
from pathlib import Path
import subprocess
import tempfile
import time
from logreview import smoothness


def assess(text, expected_fps, guests, seconds=0):
    import re
    events = [dict(tag=m[1], message=m[2]) for line in text.splitlines()
              if (m := re.search(r'\[(perf-stream|perf-window|gui-stall)\] (.*)', line))]
    report = smoothness(events)
    streams = [s for s in report['streams'] if s['decoded'] > 0]
    failures = []
    minimum_samples = max(2, seconds//5-1)
    if len(streams) < guests or report['window_samples'] < minimum_samples:
        failures.append('insufficient decoded streams or window samples')
    for s in streams:
        if s['samples'] < minimum_samples or s['fps_p50'] < expected_fps*.8:
            failures.append('delivery fps below 80% target or insufficient samples')
        if s['uploaded_fps_p50'] is None or s['uploaded_fps_p50'] < expected_fps*.8:
            failures.append('upload fps below 80% target')
        if s['dropped_pct'] > 2:
            failures.append('counter loss >2%')
        if s['max_gap_ms'] > 200:
            failures.append('delivery gap >200ms')
    if report['render_p95_ms'] is None or report['render_p95_ms'] > 33.34:
        failures.append('render p95 unavailable or >33.34ms')
    if report['stall_count']:
        failures.append('GUI stalls >100ms')
    return dict(passed=not failures, failures=sorted(set(failures)), **report)


JOIN_STAGGER_SECONDS = 8
EXIT_MARGIN_SECONDS = 15


def probe_deadline(launched, join_timeout, seconds):
    return launched + join_timeout + seconds + EXIT_MARGIN_SECONDS


def guest_failure(label, returncode, text):
    # Only fixed categories and numeric exit codes leave the private logs.
    if 'Join timeout: yes' in text:
        reason = 'join timeout before InMeeting'
    elif 'interrupted: yes' in text:
        reason = 'interrupted'
    else:
        codes = [int(code) for code in re.findall(r'\bSDKError=(-?\d+)\b', text) if int(code)]
        reason = f'SDK error {codes[-1]}' if codes else 'probe failed'
    return f'{label}: {reason} (exit {returncode})'


def main():
    p = argparse.ArgumentParser(description=__doc__)
    mode = p.add_mutually_exclusive_group(required=True)
    mode.add_argument('--fake', action='store_true')
    mode.add_argument('--live', action='store_true')
    p.add_argument('--binary', type=Path, default=Path('build/stutter/ui/omaroom'))
    p.add_argument('--spike', type=Path, default=Path('build/stutter/tools/zc-spike'))
    p.add_argument('--log', type=Path, help='current Omaroom session log (live mode)')
    p.add_argument('--meeting', help='existing meeting number (live mode)')
    p.add_argument('--guests', type=int, default=1)
    p.add_argument('--seconds', type=int, default=30)
    p.add_argument('--join-timeout', type=int, default=60)
    p.add_argument('--size', default='1536x851')
    a = p.parse_args()
    if a.join_timeout < 1:
        p.error('join-timeout must be >=1')
    if a.seconds < 12 or not 1 <= a.guests <= 8:
        p.error('seconds must be >=12; guests must be 1..8')
    if a.live and (not a.log or not a.log.is_file() or not a.meeting or not a.meeting.isdigit()):
        p.error('live mode requires --log and --meeting')
    if a.fake and (a.meeting or a.log):
        p.error('fake mode cannot accept meeting/log')
    os.umask(0o077)
    children, handles, deadlines, labels = [], [], [], []
    failures = []
    active_label = "fake UI" if a.fake else "guest 1"
    with tempfile.TemporaryDirectory(prefix='omaroom-smoothness-') as tmp:
        tmp = Path(tmp)
        env = dict(os.environ, QT_NO_GLIB='1')
        offset = a.log.stat().st_size if a.live else 0
        started = time.monotonic()
        try:
            if a.fake:
                env.update(XDG_CONFIG_HOME=str(tmp/'config'), XDG_STATE_HOME=str(tmp/'state'),
                           OMAROOM_FAKE_PATTERN='1', OMAROOM_DECODE_PATTERN='1',
                           OMAROOM_PERF_SIZE=a.size, OMAROOM_PERF_EXIT_MS=str(a.seconds*1000))
                env.setdefault('QT_QPA_PLATFORM','offscreen')
                log = tmp/'ui.log'
                handles.append(log.open('w'))
                deadlines.append(probe_deadline(time.monotonic(), 0, a.seconds))
                labels.append('fake UI')
                children.append(subprocess.Popen([str(a.binary.resolve()), '--fake', '--auto-join'], env=env,
                                                 stdout=handles[-1], stderr=subprocess.STDOUT))
            else:
                log = a.log
                for i in range(a.guests):
                    active_label = f"guest {i+1}"
                    if i: time.sleep(JOIN_STAGGER_SECONDS)
                    labels.append(active_label)
                    deadlines.append(probe_deadline(time.monotonic(), a.join_timeout, a.seconds))
                    handles.append((tmp/f'guest-{i}.log').open('w'))
                    command = [str(a.spike.resolve()), '--meeting', a.meeting, '--virtual-camera',
                               '--name', f'Smoothness-{i+1}', '--seconds', str(a.seconds),
                               '--join-timeout', str(a.join_timeout), '--sdk-data-dir', f'smoothness-{os.getpid()}-{i}']
                    if os.environ.get('OMAROOM_TEST_PASSCODE'):
                        command += ['--passcode', os.environ['OMAROOM_TEST_PASSCODE']]
                    children.append(subprocess.Popen(command, env=env, stdout=handles[-1], stderr=subprocess.STDOUT))
            for label, child, deadline, handle in zip(labels, children, deadlines, handles):
                try:
                    child.wait(timeout=max(0, deadline-time.monotonic()))
                except subprocess.TimeoutExpired:
                    failures.append(f'{label}: exceeded join + capture + cleanup deadline')
                    continue
                if child.returncode:
                    failures.append(guest_failure(label, child.returncode, Path(handle.name).read_text(errors='replace')))
            with log.open('rb') as f:
                f.seek(offset)
                text = f.read().decode(errors='replace')
            result = assess(text, 30 if a.fake else 15, 1 if a.fake else a.guests, a.seconds)
            if time.monotonic()-started < a.seconds-1:
                result['passed'] = False
                result['failures'].append('probe ended before requested duration')
            if failures:
                result['passed'] = False
                result['failures'].extend(failures)
            print(json.dumps(result, indent=2))
            return 0 if result['passed'] else 1
        except OSError as error:
            print(json.dumps(dict(passed=False, failures=[f'{active_label}: launch or log I/O failure (errno {error.errno})'])))
            return 1
        finally:
            for child in children:
                if child.poll() is None:
                    child.terminate()
                    try: child.wait(timeout=3)
                    except subprocess.TimeoutExpired: child.kill(); child.wait()
            for handle in handles: handle.close()


if __name__ == '__main__':
    raise SystemExit(main())
