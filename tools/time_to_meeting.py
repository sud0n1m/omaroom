#!/usr/bin/env python3
"""Desktop-handler TTM trials. Running trials joins real meetings; --parse does not."""
import argparse
import datetime as dt
import fcntl
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import time
from urllib.parse import urlencode

PHASES = ["process start", "Qt app created", "window first frame shown", "SDK initialized",
          "SDK authenticated (Ready)", "URL parsed", "ownership known", "fresh ZAK fetched",
          "Join/Start sent", "In meeting", "audio connected", "first remote video frame",
          "first self frame", "meetings list shown"]
NATIVE_PHASES = ["native meeting window", "participant observed join"]
PHASE_LINE = re.compile(r"\[ttm\] process_ms=(\d+) launch_ms=(\d+) epoch_ms=(\d+) phase=(.+)$")


def parse_log(text):
    """Ignore unrelated/malformed lines and repeated phases; retain first occurrence."""
    result = {}
    for line in text.splitlines():
        match = PHASE_LINE.search(line)
        if not match or match[4] not in PHASES:
            continue
        process, launch, epoch = map(int, match.group(1, 2, 3))
        if launch < process or epoch <= 0:
            continue
        result.setdefault(match[4], {"process_ms": process, "launch_ms": launch, "epoch_ms": epoch})
    return result


def summarize(trials, native=False):
    result = {}
    for phase in NATIVE_PHASES if native else PHASES:
        values = [t["phases"][phase]["launch_ms"] for t in trials if phase in t["phases"]]
        result[phase] = {"samples": len(values), "missing": len(trials) - len(values),
                         "median_ms": statistics.median(values) if values else None,
                         "min_ms": min(values) if values else None, "max_ms": max(values) if values else None}
    return result


def participant_join(text, name, launch_epoch):
    # The host's log is timestamped in its local timezone. Run both sides on the
    # same host/clock; record only lines appended after this trial's launch.
    target = re.compile(r"\d+:" + re.escape(name) + r"(?: (?:self|host|cohost|muted|unmuted|video|share|hand|talking))*$")
    for line in text.splitlines():
        if "[spike] participants " not in line:
            continue
        if not any(target.fullmatch(part.strip()) for part in line.split(" | ")[1:]):
            continue
        try:
            epoch = int(dt.datetime.strptime(line[:23], "%Y-%m-%d %H:%M:%S.%f").timestamp() * 1000)
        except ValueError:
            continue
        if epoch >= launch_epoch:
            return {"launch_ms": epoch - launch_epoch, "epoch_ms": epoch}
    return None


def participant_present(text, name):
    snapshots = [line for line in text.splitlines() if "[spike] participants " in line]
    if not snapshots:
        return None
    return participant_join(snapshots[-1], name, 0) is not None


def wait_for_departure(log_path, name, timeout):
    """Keep killed clients out of the next trial; settling is not launch time."""
    deadline = time.monotonic() + timeout
    announced = False
    while True:
        try:
            text = log_path.read_text(errors="replace")
        except FileNotFoundError:
            text = ""
        if participant_present(text, name) is False:
            return
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise RuntimeError(f"Host log did not confirm departure of {name!r} within {timeout:g} s; "
                               "check --participant-log/--participant-name or increase --settle-timeout")
        if not announced:
            print(f"Waiting up to {timeout:g} s for the host participant snapshot to clear {name!r}", file=sys.stderr)
            announced = True
        time.sleep(min(2, remaining))


def run(*args, **kwargs):
    return subprocess.run(args, text=True, capture_output=True, check=True, timeout=10, **kwargs)


def stop_client(native):
    # Never kill the hosting zc-spike. TERM first so SDK/log cleanup can finish.
    names = ["omaroom"] + (["zoom", "ZoomLauncher"] if native else [])
    for name in names:
        subprocess.run(["pkill", "-u", str(os.getuid()), "-x", name], check=False,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        if all(subprocess.run(["pgrep", "-u", str(os.getuid()), "-x", name],
                             stdout=subprocess.DEVNULL).returncode != 0 for name in names):
            return
        time.sleep(.1)
    for name in names:
        subprocess.run(["pkill", "-KILL", "-u", str(os.getuid()), "-x", name], check=False,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for name in names:
        if subprocess.run(["pgrep", "-u", str(os.getuid()), "-x", name], stdout=subprocess.DEVNULL).returncode == 0:
            raise RuntimeError(f"Could not stop {name}")


def write_marker(runtime, epoch):
    path = runtime / "omaroom-launch-epoch-ms"
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
    with os.fdopen(fd, "w") as stream:
        stream.write(str(epoch) + "\n")
    return path


def trial(args, url, runtime):
    stop_client(args.native)
    wait_for_departure(args.participant_log, args.participant_name, args.settle_timeout)
    before = set(args.log_dir.glob("omaroom-*.log"))
    participant_offset = args.participant_log.stat().st_size if args.participant_log else 0
    phases, source = {}, None
    # Use the same two timing samples for xdg-open and native polling.
    start_mono = time.monotonic()
    epoch = time.time_ns() // 1_000_000
    marker = None if args.native else write_marker(runtime, epoch)
    env = os.environ.copy()
    env["OMAROOM_LAUNCH_EPOCH_MS"] = str(epoch)
    try:
        # A portal may return before the handler starts; never time only xdg-open.
        opener = subprocess.Popen(["xdg-open", url], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        deadline = start_mono + args.timeout
        while time.monotonic() < deadline:
            code = opener.poll()
            if code is not None and code != 0:
                raise RuntimeError(f"xdg-open failed with exit {code}")
            if args.native:
                if "native meeting window" not in phases:
                    clients = json.loads(run("hyprctl", "clients", "-j").stdout)
                    if any(re.search(r"zoom", c.get("class", ""), re.I) and
                           re.search(args.native_title, c.get("title", "")) for c in clients):
                        phases["native meeting window"] = {"launch_ms": round((time.monotonic() - start_mono) * 1000),
                                                           "epoch_ms": time.time_ns() // 1_000_000}
                if "participant observed join" not in phases:
                    with args.participant_log.open("rb") as stream:
                        stream.seek(participant_offset)
                        joined = participant_join(stream.read().decode(errors="replace"), args.participant_name, epoch)
                    if joined:
                        phases["participant observed join"] = joined
                if all(p in phases for p in NATIVE_PHASES):
                    break
            else:
                candidates = [source] if source else sorted(set(args.log_dir.glob("omaroom-*.log")) - before)
                for candidate in candidates:
                    try:
                        parsed = parse_log(candidate.read_text(errors="replace"))
                    except FileNotFoundError:
                        continue
                    start = parsed.get("process start")
                    if start and start["epoch_ms"] >= epoch:
                        # Prove that the app accepted our epoch; no silent process-only timing.
                        if abs(start["epoch_ms"] - start["launch_ms"] - epoch) > 2:
                            raise RuntimeError("App did not consume this trial's launch epoch; rebuild/install it")
                        source, phases = candidate, parsed
                if "first remote video frame" in phases:
                    break
            time.sleep(.05)
        endpoint = all(p in phases for p in NATIVE_PHASES) if args.native else "first remote video frame" in phases
        return {"launch_epoch_ms": epoch, "status": "complete" if endpoint else "timeout",
                "session_log": str(source) if source else None, "phases": phases}
    finally:
        if marker:
            marker.unlink(missing_ok=True)
        if 'opener' in locals() and opener.poll() is None:
            opener.terminate()
            try:
                opener.wait(timeout=2)
            except subprocess.TimeoutExpired:
                opener.kill()
                opener.wait()


def report(trials, native, output):
    summary = summarize(trials, native)
    print(f"{'Phase (click-relative)':32} {'n':>4} {'median':>10} {'min':>10} {'max':>10}")
    for name, row in summary.items():
        cells = ["—" if row[k] is None else f"{row[k]:.1f}" for k in ("median_ms", "min_ms", "max_ms")]
        print(f"{name:32} {row['samples']:>2}/{len(trials):<1} {cells[0]:>10} {cells[1]:>10} {cells[2]:>10}")
    payload = {"mode": "native" if native else "omaroom", "unit": "ms", "trials": trials, "summary": summary}
    encoded = json.dumps(payload, indent=2)
    print(encoded)
    if output:
        # Phase data only, not copies of session logs, URLs, passcodes or tokens.
        fd = os.open(output, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | os.O_NOFOLLOW, 0o600)
        os.fchmod(fd, 0o600)
        with os.fdopen(fd, "w") as stream:
            stream.write(encoded + "\n")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--meeting", help="Meeting number; joins through zoommtg://zoom.us/join?confno=N")
    parser.add_argument("--passcode", default="", help="Optional invitation pwd token; never printed in the report")
    parser.add_argument("--trials", "-n", type=int, default=3)
    parser.add_argument("--timeout", type=float, default=90)
    parser.add_argument("--settle-timeout", type=float, default=120,
                        help="Seconds to wait for host-confirmed departure before each trial (default: 120; polls every 2 s)")
    parser.add_argument("--native", action="store_true")
    parser.add_argument("--desktop-handler", help="Temporary MIME handler (default: omaroom.desktop or Zoom.desktop)")
    parser.add_argument("--native-title", default=r"(?i)^Zoom Meeting$", help="Regex matching the meeting window, not Zoom's home window")
    parser.add_argument("--participant-log", type=Path)
    parser.add_argument("--participant-name", help="Exact measured client's display name (Omaroom or native), distinct from the host")
    parser.add_argument("--log-dir", type=Path, default=Path(os.environ.get("XDG_STATE_HOME", Path.home() / ".local/state")) / "omaroom/logs")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--parse", type=Path, nargs="+", help="Only parse existing Omaroom logs; no processes launched or killed")
    args = parser.parse_args(argv)
    if args.parse:
        if args.native:
            parser.error("--parse accepts Omaroom phase logs only")
        trials = [{"session_log": str(p), "status": "parsed", "phases": parse_log(p.read_text())} for p in args.parse]
        report(trials, False, args.output)
        return 0
    if not args.meeting or not re.fullmatch(r"\d{9,11}", args.meeting):
        parser.error("--meeting requires a 9–11 digit meeting number")
    if not 1 <= args.trials <= 100 or not 0 < args.timeout < 300:
        parser.error("--trials must be 1–100 and --timeout must be greater than 0 and less than 300 seconds")
    if not math.isfinite(args.settle_timeout) or args.settle_timeout <= 0:
        parser.error("--settle-timeout must be a finite positive number of seconds")
    if not args.participant_log or not args.participant_name:
        parser.error("Both Omaroom and native trials require --participant-log and --participant-name for departure settling")
    runtime = Path(os.environ["XDG_RUNTIME_DIR"])
    if runtime.stat().st_uid != os.getuid() or runtime.stat().st_mode & 0o077:
        raise RuntimeError("XDG_RUNTIME_DIR must be private and owned by the current user")
    lock_fd = os.open(runtime / "omaroom-ttm.lock", os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
    with os.fdopen(lock_fd, "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        mime = "x-scheme-handler/zoommtg"
        previous = run("xdg-mime", "query", "default", mime).stdout.strip()
        if not previous:
            raise RuntimeError("Register a zoommtg desktop handler first so it can be restored")
        handler = args.desktop_handler or ("Zoom.desktop" if args.native else "omaroom.desktop")
        trials = []
        try:
            run("xdg-mime", "default", handler, mime)
            if run("xdg-mime", "query", "default", mime).stdout.strip() != handler:
                raise RuntimeError(f"Desktop handler {handler} is not installed/registered")
            for index in range(args.trials):
                query = {"confno": args.meeting}
                if args.passcode:
                    query["pwd"] = args.passcode
                result = trial(args, "zoommtg://zoom.us/join?" + urlencode(query), runtime)
                trials.append(result)
                print(f"Trial {index + 1}/{args.trials}: {result['status']}", file=sys.stderr)
        finally:
            try:
                stop_client(args.native)
            finally:
                run("xdg-mime", "default", previous, mime)
        report(trials, args.native, args.output)
        return 0 if all(t["status"] == "complete" for t in trials) else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        print(f"time_to_meeting: {error}", file=sys.stderr)
        raise SystemExit(2)
