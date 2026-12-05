#!/usr/bin/env python3
"""Offline UI soak. A short run is a smoke check, not a long-term leak proof."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys


def assess(data, log, seconds):
    failures = []
    if '[error]' in log.lower():
        failures.append('event log contains [error]')
    if 'In meeting:' not in log:
        failures.append('fake meeting never reached InMeeting')
    if (data['exit_code'] != 0 or data['sample_seconds'] < seconds - 1 or
            not data['samples'] or data['samples'][-1]['seconds'] < seconds - 1):
        failures.append('app exited early or unsuccessfully')
    warmup = min(120, seconds / 3) if seconds < 180 else 120
    stable = [r for r in data['samples'] if r['seconds'] >= warmup]
    if len(stable) < 2 or stable[0]['rss_mib'] <= 0:
        return failures + ['insufficient memory samples'], None
    baseline = stable[0]['rss_mib']
    growth = (max(r['rss_mib'] for r in stable) / baseline - 1) * 100
    if max(r['rss_mib'] for r in stable) / baseline > 1.1:
        failures.append(f'RSS grew {growth:.2f}% after warmup (limit 10%)')
    return failures, dict(warmup_seconds=warmup, baseline_rss_mib=baseline,
                         peak_rss_mib=max(r['rss_mib'] for r in stable), growth_percent=growth)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', default='build/reliability/ui/omaroom')
    parser.add_argument('--seconds', type=int, default=1800)
    parser.add_argument('--output', type=Path, default=Path('build/soak/result.json'))
    args = parser.parse_args()
    if args.seconds < 30:
        parser.error('duration must be at least 30 seconds')
    env = os.environ.copy()
    env.setdefault('QT_QPA_PLATFORM', 'offscreen')
    env.setdefault('QT_QUICK_BACKEND', 'software')
    env['QT_IM_MODULE'] = 'compose'
    command = [sys.executable, str(Path(__file__).with_name('perfstat.py')), '--binary', args.binary,
               '--mode', 'gallery', '--seconds', str(args.seconds), '--warmup', '0', '--interval', '10',
               '--quiet-render', '--output', str(args.output)]
    result = subprocess.run(command, env=env)
    if result.returncode:
        raise SystemExit(result.returncode)
    data = json.loads(args.output.read_text())
    log = args.output.with_suffix('.log').read_text(errors='replace')
    state = args.output.with_suffix('.state') / 'omaroom/logs/latest'
    if state.exists():
        log += state.read_text(errors='replace')
    failures, memory = assess(data, log, args.seconds)
    verdict = dict(passed=not failures, duration_seconds=args.seconds, memory=memory,
                   cpu_percent=data['cpu_percent'], failures=failures)
    args.output.with_suffix('.verdict.json').write_text(json.dumps(verdict, indent=2) + '\n')
    print(json.dumps(verdict, indent=2))
    raise SystemExit(bool(failures))


if __name__ == '__main__':
    main()
