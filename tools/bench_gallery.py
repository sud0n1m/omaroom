#!/usr/bin/env python3
"""Many-participant gallery benchmark on the fake SDK in a private headless
compositor, so results do not depend on the desktop (lock, DPMS, other windows).

  tools/bench_gallery.py --binary build/ui/omaroom --label base --counts 9 25 49 --repeat 2

Each run is tools/perfstat.py --mode galleryN (N remote 30 fps senders at the
subscribed class, staggered phases, sender timestamps). Writes
build/bench/<label>-gN-rK.json and prints a table. The compositor is headless
sway (WLR_BACKENDS=headless, pixman) at 2560x1600, scale 2, found via
$OMAROOM_BENCH_SWAY or ~/.local/opt/sysdeps/usr/bin/sway; --wayland reuses an
existing compositor instead. On machines without a GPU the client renders with
llvmpipe: its threads are reported separately as 'software GPU' and are a
proxy for GPU load, not CPU the app would spend on real hardware.
"""
import argparse, json, os, shutil, statistics, subprocess, sys, tempfile, time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def start_sway(conf):
    sway = os.environ.get('OMAROOM_BENCH_SWAY') or str(Path.home()/'.local/opt/sysdeps/usr/bin/sway')
    if not Path(sway).exists(): sway = shutil.which('sway')
    if not sway: raise SystemExit('sway not found (set OMAROOM_BENCH_SWAY or use --wayland)')
    env = {k: v for k, v in os.environ.items() if k not in ('WAYLAND_DISPLAY', 'DISPLAY', 'SWAYSOCK', 'HYPRLAND_INSTANCE_SIGNATURE')}
    lib = Path(sway).resolve().parent.parent/'lib'
    if lib.exists(): env['LD_LIBRARY_PATH'] = f"{lib}:{env.get('LD_LIBRARY_PATH','')}"
    env.update(WLR_BACKENDS='headless', WLR_HEADLESS_OUTPUTS='1', WLR_RENDERER='pixman', WLR_LIBINPUT_NO_DEVICES='1')
    runtime = Path(os.environ['XDG_RUNTIME_DIR'])
    before = set(runtime.glob('wayland-*'))
    log = tempfile.NamedTemporaryFile(prefix='bench-sway-', suffix='.log', delete=False)
    proc = subprocess.Popen([sway, '-c', str(conf)], env=env, stdout=log, stderr=log)
    for _ in range(100):
        new = [p for p in set(runtime.glob('wayland-*')) - before if not p.name.endswith('.lock')]
        if new: return proc, new[0].name
        time.sleep(.05)
    proc.terminate(); raise SystemExit(f'headless sway did not start; see {log.name}')


def row(path):
    d = json.loads(Path(path).read_text()); t = d['telemetry']; r = d['cpu_by_role']
    return dict(total=d['cpu_percent']['mean'], app=d['cpu_app_percent'], gpu=r.get('software GPU', 0),
                producer=r.get('fake producer', 0), gui=r.get('GUI', 0), rss=d['rss_mib']['mean'],
                fps=(t['rendered_fps'] or {}).get('mean'), frame95=(t['frame_p95_ms'] or {}).get('mean'),
                present95=(t['presented_interval_p95_ms'] or {}).get('p50'),
                delivered=t['delivered_fps_total'], uploaded=t['uploaded_fps_total'],
                late=(t['drops_per_second'] or {}).get('late_drops'), stalls=t['gui_stalls'],
                mpix=t['delivered_megapixels_per_second'], streams=t['remote_streams'])


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--binary', default=str(ROOT/'build/ui/omaroom'))
    p.add_argument('--label', required=True)
    p.add_argument('--counts', type=int, nargs='+', default=[9, 25, 49])
    p.add_argument('--repeat', type=int, default=1)
    p.add_argument('--seconds', type=float, default=20)
    p.add_argument('--warmup', type=float, default=5)
    p.add_argument('--wayland', help='Use this existing WAYLAND_DISPLAY instead of headless sway')
    p.add_argument('--refresh', type=int, choices=[60, 120], default=60, help='Headless output refresh rate')
    p.add_argument('--out', type=Path, default=ROOT/'build/bench')
    p.add_argument('--env', action='append', default=[], help='KEY=VALUE for the client (A/B switches)')
    a = p.parse_args()
    sway = None
    display = a.wayland
    if not display: sway, display = start_sway(ROOT/('tools/bench/sway-headless.conf' if a.refresh == 60 else 'tools/bench/sway-headless-120.conf'))
    results = {}
    try:
        for n in a.counts:
            for k in range(a.repeat):
                out = a.out/f'{a.label}-g{n}-r{k}.json'
                env = dict(os.environ, WAYLAND_DISPLAY=display)
                env.update(kv.split('=', 1) for kv in a.env)
                subprocess.run([sys.executable, str(ROOT/'tools/perfstat.py'), '--binary', a.binary, '--mode', f'gallery{n}',
                                '--seconds', str(a.seconds), '--warmup', str(a.warmup), '--allow-software',
                                '--quiet-render', '--output', str(out)], env=env, check=True, stdout=subprocess.DEVNULL)
                results.setdefault(n, []).append(row(out))
    finally:
        if sway: sway.terminate(); sway.wait(timeout=5)
    cols = ['total', 'app', 'gui', 'gpu', 'producer', 'rss', 'fps', 'frame95', 'present95', 'delivered', 'uploaded', 'late', 'stalls', 'mpix']
    print(f"{'N':>3} " + ' '.join(f'{c:>9}' for c in cols))
    summary = {}
    for n, rows in results.items():
        mean = {c: statistics.mean(r[c] for r in rows if r[c] is not None) if any(r[c] is not None for r in rows) else None for c in cols}
        summary[n] = mean
        print(f'{n:>3} ' + ' '.join(f'{mean[c]:9.2f}' if mean[c] is not None else f"{'-':>9}" for c in cols))
    (a.out/f'{a.label}-summary.json').write_text(json.dumps(summary, indent=2)+'\n')


if __name__ == '__main__': main()
