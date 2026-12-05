#!/usr/bin/env python3
"""Linux Omaroom sampler. CPU uses 100% per core; attach never controls a meeting.
Examples:
  tools/perfstat.py --binary build/perf/ui/omaroom --mode gallery --seconds 20 --output build/gallery.json
  tools/perfstat.py --pid PID --seconds 60 --event-log /path/to/session.log --output build/live.json
  tools/perfstat.py --binary build/perf/ui/omaroom --mode real --seconds 60
Real launch starts the ordinary UI: joining remains a manual parent action.
"""
import argparse
import datetime
import json
import os
from pathlib import Path
import re
import shutil
import signal
import statistics
import subprocess
import time


def tasks(pid):
    result = {}
    for path in Path(f'/proc/{pid}/task').glob('*/stat'):
        try:
            raw = path.read_text(); end = raw.rindex(')')
            fields = raw[end + 2:].split()
            if fields[0] in ('Z','X'): continue
            result[int(path.parent.name)] = (raw[raw.index('(')+1:end], int(fields[11])+int(fields[12]))
        except (OSError, ValueError, IndexError):
            pass
    return result


def rss(pid):
    try:
        return int(Path(f'/proc/{pid}/statm').read_text().split()[1]) * os.sysconf('SC_PAGE_SIZE') / 1048576
    except (OSError, IndexError):
        return 0


def summary(values):
    if not values: return None
    values = sorted(values)
    return {'mean': statistics.mean(values), 'p50': statistics.median(values),
            'p95': values[min(len(values)-1, int(len(values)*.95))], 'max': max(values), 'count': len(values)}


def role(tid, name, pid):
    if tid == pid: return 'GUI'
    for pattern, label in [('QSGRender', 'render'), ('zc-sdk', 'SDK worker'), ('zc-fake', 'fake producer'),
                           ('zc-portal', 'portal control'), ('zc-share', 'portal conversion'),
                           ('mic-met', 'mic meter'), ('llvmpipe', 'software GPU')]:
        if pattern in name: return label
    return 'driver/SDK/other (see native name)'


def frame_timings(text):
    # Basic includes polish; threaded reports polish separately on the GUI thread.
    return re.findall(r'frame rendered in (\d+)ms, (?:polish=\d+, )?sync=(\d+), render=(\d+), swap=(\d+)', text)


def fields(line):
    return dict(kv.split('=', 1) for kv in line.split() if '=' in kv)


def telemetry(text):
    """Summarise in-app [perf-stream]/[perf-window]/[gui-stall] lines (5 s windows)."""
    streams = [fields(m) for m in re.findall(r'\[perf-stream\] (.*)', text)]
    windows = [fields(m) for m in re.findall(r'\[perf-window\] (.*)', text)]
    remote = [s for s in streams if s.get('kind') == 'video']
    def num(rows, key):
        return [float(r[key]) for r in rows if key in r]
    def total(rows, key):
        per = {}
        for r in rows:
            if key in r: per.setdefault(r.get('user'), []).append(float(r[key]))
        return sum(statistics.mean(v) for v in per.values()) if per else None
    seconds = sum(float(w.get('seconds', 0)) for w in windows) or None
    drops = {k: sum(num(remote, k)) for k in ('late_drops', 'overflow_drops', 'pinned', 'unread')}
    pixels = 0.0
    for r in remote:
        w, h = (int(x) for x in r.get('size', '0x0').split('x'))
        pixels += w * h * float(r.get('delivered_fps', 0))
    return {'stream_windows': len(remote), 'remote_streams': len({r.get('user') for r in remote}),
            'delivered_fps_total': total(remote, 'delivered_fps'), 'uploaded_fps_total': total(remote, 'uploaded_fps'),
            'presented_interval_p95_ms': summary(num(remote, 'presented_interval_p95_ms')),
            'drops_per_second': {k: v/seconds for k, v in drops.items()} if seconds else None,
            'delivered_megapixels_per_second': pixels/len(windows)/1e6 if windows else None,
            'rendered_fps': summary(num(windows, 'rendered_fps')), 'frame_p95_ms': summary(num(windows, 'frame_p95_ms')),
            'render_p95_ms': summary(num(windows, 'render_p95_ms')), 'gui_stalls': len(re.findall(r'\[gui-stall\] ', text)),
            'window_size': windows[-1].get('size') if windows else None}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--binary', default='build/perf/ui/omaroom')
    p.add_argument('--mode', default='gallery', help='idle, gallery, nine, share, real, or galleryN (N remote 30 fps senders)')
    p.add_argument('--pid', type=int)
    p.add_argument('--render-loop', choices=['basic','threaded'])
    p.add_argument('--backend', choices=['opengl','vulkan'])
    p.add_argument('--silent', action='store_true', help='Fake microphone emits zero')
    p.add_argument('--no-qsg-timing', action='store_true')
    p.add_argument('--allow-software', action='store_true', help='Explicitly permit llvmpipe/software performance evidence')
    p.add_argument('--snapshot', type=Path, help='Fake-only deterministic whole-window screenshot')
    p.add_argument('--seconds', type=float, default=20)
    p.add_argument('--warmup', type=float, default=3)
    p.add_argument('--interval', type=float, default=.25)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--event-log', type=Path)
    p.add_argument('--quiet-render', action='store_true', help='Disable per-frame Qt logging and GPU sampler for soak runs')
    args = p.parse_args()
    if args.mode not in ('idle', 'gallery', 'nine', 'share', 'real') and not re.fullmatch(r'gallery\d+', args.mode): p.error('invalid mode')
    if min(args.seconds, args.interval) <= 0 or args.warmup < 0: p.error('invalid duration')
    if args.pid is not None and args.pid <= 0: p.error('PID must be positive')
    if args.snapshot and (args.pid or args.mode == 'real'): p.error('snapshot requires a fake launch')
    if args.snapshot: args.warmup, args.seconds = 0, 2
    os.umask(0o077)
    args.output = args.output.resolve(); args.output.parent.mkdir(parents=True, exist_ok=True)
    logpath = args.output.with_suffix('.log')
    env = os.environ.copy()
    if args.render_loop: env['QSG_RENDER_LOOP'] = args.render_loop
    if args.backend: env['QSG_RHI_BACKEND'] = args.backend
    if not args.quiet_render:
        env.update(QSG_RENDER_TIMING='1', QSG_INFO='1', QT_LOGGING_RULES='qt.scenegraph.time.*=true')
    if args.no_qsg_timing or args.quiet_render: env.update(QSG_RENDER_TIMING='0', QT_LOGGING_RULES='qt.scenegraph.time.*=false')
    if args.silent: env['OMAROOM_PERF_SILENT'] = '1'
    proc = None; launched = time.time(); gpu = None; gpufile = None
    with logpath.open('w') as log:
        if args.pid:
            pid = args.pid
        else:
            command = [str(Path(args.binary).resolve())]
            if args.mode != 'real':
                command += ['--fake']
                if args.mode != 'idle': command += ['--auto-join']
                env['OMAROOM_PERF_SCENARIO'] = args.mode
                if args.snapshot: env['OMAROOM_PERF_SNAPSHOT'] = str(args.snapshot.resolve())
                # Private fake settings/logs, keeping the user's Omarchy theme readable.
                state = args.output.with_suffix('.state'); state.mkdir(exist_ok=True)
                theme = Path(os.environ.get('XDG_STATE_HOME', str(Path.home()/'.local/state'))) / 'omarchy'
                if theme.exists() and not (state/'omarchy').exists(): (state/'omarchy').symlink_to(theme)
                env['XDG_STATE_HOME'] = str(state)
                env['XDG_CONFIG_HOME'] = str(state/'config')
                env['OMAROOM_PERF_EXIT_MS'] = str(int((args.warmup + args.seconds + 2)*1000))
            launched = time.time()
            proc = subprocess.Popen(command, env=env, stdout=log, stderr=log)
            pid = proc.pid
        time.sleep(args.warmup)
        previous = tasks(pid)
        if not previous: raise SystemExit(f'Process {pid} unavailable; see {logpath}')
        if not args.quiet_render and shutil.which('intel_gpu_top'):
            gpufile = args.output.with_suffix('.gpu.json').open('w')
            gpu = subprocess.Popen(['intel_gpu_top', '-J', '-s', '1000'], stdout=gpufile, stderr=log)
        sample_wall_start = time.time()
        start = last = time.monotonic(); lost_target = False; totals = {}; samples = []; memory = []; timeline = []
        hz = os.sysconf('SC_CLK_TCK')
        try:
            while time.monotonic() - start < args.seconds:
                time.sleep(min(args.interval, max(0, args.seconds - (time.monotonic()-start))))
                now = time.monotonic(); current = tasks(pid); cpu = 0
                if not current:
                    lost_target = True
                    break
                for tid, (name, ticks) in current.items():
                    delta = max(0, ticks - previous.get(tid, (name, ticks))[1])
                    row = totals.setdefault(tid, {'tid': tid, 'name': name, 'role': role(tid, name, pid), 'ticks': 0})
                    row['ticks'] += delta; cpu += delta / hz / (now-last)*100
                samples.append(cpu); memory.append(rss(pid)); previous = current; last = now
                timeline.append(dict(seconds=now-start, cpu_percent=cpu, rss_mib=memory[-1]))
        finally:
            elapsed = time.monotonic()-start
            sample_wall_end = time.time()
            if proc and args.mode != 'real':
                try: proc.wait(timeout=5)
                except subprocess.TimeoutExpired: proc.terminate(); proc.wait(timeout=5)
            # A real process is deliberately left running after the sample.
            if gpu:
                if gpu.poll() is None: gpu.send_signal(signal.SIGINT)
                try: gpu.wait(timeout=5)
                except subprocess.TimeoutExpired: gpu.kill(); gpu.wait()
                gpufile.close()
        for row in totals.values(): row['cpu_percent'] = row.pop('ticks')/hz/elapsed*100
    if not samples: raise SystemExit(f'No samples collected; see {logpath}')
    text = (args.event_log or logpath).read_text(errors='replace')
    ready = re.search(r'^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+) \[state\] Ready to join', text, re.M)
    first = re.search(r'^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+).*PERF first-window-frame width=(\d+) height=(\d+) dpr=([\d.]+)', text, re.M)
    first_ms = (datetime.datetime.fromisoformat(first[1]).timestamp()-launched)*1000 if first and not args.pid else None
    startup = (datetime.datetime.fromisoformat(ready[1]).timestamp()-launched)*1000 if ready and not args.pid else None
    # Exclude initialization/warmup/teardown. Qt phase timings are integer ms
    # and include a swap wait; they are not decode-to-display latency.
    records = []
    for line in text.splitlines():
        try: stamp = datetime.datetime.fromisoformat(line[:23]).timestamp()
        except ValueError: continue
        if sample_wall_start <= stamp <= sample_wall_end: records.append(line)
    measured = '\n'.join(records)
    timings = frame_timings(measured)
    render = [float(row[2]) for row in timings]
    frame = [float(row[0]) for row in timings]
    renderer = re.search(r'OpenGL VENDOR: (.+)', text)
    renderer = renderer[1] if renderer else None
    if renderer is None:
        device = re.search(r'(?:Using physical device|Physical device [^:]*:|Device name:) (.+)', text, re.I)
        renderer = device[1] if device else None
    effective_backend = re.search(r'Creating QRhi with backend (\w+)', text)
    effective_loop = re.search(r'(basic|threaded) render loop', text, re.I)
    software = 'llvmpipe' in text.lower() or 'software GPU' in str(totals.values())
    roles = {}
    for row in totals.values(): roles[row['role']] = roles.get(row['role'], 0) + row['cpu_percent']
    # App CPU excludes the fake producer (stands in for SDK decode) and
    # llvmpipe rasterizer threads (stand in for GPU work on this machine).
    app_cpu = sum(v for k, v in roles.items() if k not in ('fake producer', 'software GPU'))
    data = {'renderer': renderer, 'cpu_by_role': roles, 'cpu_app_percent': app_cpu,
            'telemetry': telemetry(measured), 'software_renderer': software, 'mode': 'attach' if args.pid else args.mode, 'pid': pid, 'sample_seconds': elapsed,
            'complete': not lost_target, 'effective_backend': effective_backend[1] if effective_backend else None,
            'effective_render_loop': effective_loop[1] if effective_loop else None,
            'cpu_percent': summary(samples), 'rss_mib': summary(memory), 'samples': timeline,
            'threads': sorted(totals.values(), key=lambda row: -row['cpu_percent']),
            'startup_ready_ms': startup, 'startup_first_frame_ms': first_ms,
            'window': list(first.groups()[1:]) if first else None, 'silent': args.silent, 'sample_wall_start': sample_wall_start, 'sample_wall_end': sample_wall_end,
            'scenegraph_frames_per_second': len(timings)/elapsed if not args.no_qsg_timing and 'frame rendered in' in text else None, 'scenegraph_render_ms': summary(render), 'scenegraph_total_ms': summary(frame),
            'scenegraph_sync_ms': summary([float(row[1]) for row in timings]),
            'scenegraph_swap_ms': summary([float(row[3]) for row in timings]),
            'gpu': 'system-wide raw JSON in .gpu.json' if gpu and gpu.returncode == 0 else 'unavailable (no root attempted)',
            'log': str(logpath), 'exit_code': proc.returncode if proc else None,
            'environment': {k: env.get(k) for k in ['QT_QPA_PLATFORM','QSG_RENDER_LOOP','QSG_RHI_BACKEND','QT_QUICK_BACKEND','WAYLAND_DISPLAY']}}
    args.output.write_text(json.dumps(data, indent=2)+'\n')
    print(f"{data['mode']:8} CPU {statistics.mean(samples):6.2f}%  RSS {statistics.mean(memory):7.1f} MiB  Ready {startup if startup is not None else 'n/a'} ms")
    print(f"  app CPU (excl. fake producer + llvmpipe) {app_cpu:6.2f}%  roles: " + ', '.join(f'{k} {v:.1f}' for k, v in sorted(roles.items(), key=lambda kv: -kv[1])))
    print(f"  telemetry: {json.dumps(data['telemetry'])}")
    print(f"  SG frames/s: {data['scenegraph_frames_per_second']}; render ms: {data['scenegraph_render_ms']}; GPU: {data['gpu']}")
    print('  TID      CPU%  role / native name')
    for row in data['threads']:
        print(f"  {row['tid']:<7} {row['cpu_percent']:6.2f}  {row['role']} / {row['name']}")
    print(f'JSON: {args.output}')
    if lost_target: raise SystemExit('Target exited during sampling; incomplete result, not valid performance evidence.')
    if software and not args.allow_software:
        raise SystemExit('Rejected software-rendered measurement; GPU device access is required (or explicitly --allow-software).')
    if proc and proc.returncode not in (0, None): raise SystemExit(1)


if __name__ == '__main__': main()
