#!/usr/bin/env python3
"""Bounded two-process spike runner. No raw child output reaches the terminal."""
import argparse
import os
from pathlib import Path
import re
import signal
import statistics
import subprocess
import time

ROOT = Path(__file__).resolve().parent.parent


def has(log, pattern):
    return re.search(pattern, log, re.MULTILINE) is not None


def evidence(log, pattern):
    # Patterns below allow only fixed phrases, enumerated states and numbers.
    # Do not echo arbitrary SDK/chat/name/detail text, which may contain secrets.
    match = re.search(pattern, log, re.MULTILINE)
    return match.group(0) if match else "missing expected evidence"


def camera_send_recovered(log):
    """Permit SDKERR_WRONG_USAGE before the first accepted frame only when
    the source subsequently renegotiates, restarts and sends successfully.
    Do not hide a mid-stream error or an unrecovered startup failure.
    """
    accepted = False
    for match in re.finditer(r"\bsendVideoFrame SDKError=([0-9]+) sent=([0-9]+)\b", log):
        error, sent = map(int, match.groups())
        if error == 0:
            accepted |= sent > 0
        elif (error == 2 and sent >= 100 and accepted
              and re.match(r"[^\n]*\n[^\n]*virtual camera onStopSend\n[^\n]*virtual camera onUninitialized", log[match.end():])
              and not has(log[match.end():], r"sendVideoFrame|virtual camera onStartSend")
              and has(log[match.end():], r"state Ended:")):
            continue
        elif error != 2 or sent != 0 or accepted:
            return False
        elif not has(log[match.end():], r"virtual camera onStopSend[\s\S]*virtual camera onPropertyChange[\s\S]*virtual camera onStartSend[\s\S]*sendVideoFrame SDKError=0 sent=[1-9][0-9]*\b"):
            return False
    return accepted


def audio_phases(values):
    """Infer sustained high/low phases, rejecting isolated peaks and noise.

    At 10 Hz a phase must have >=3 readings (~300 ms). A three-point median
    removes isolated outliers; quartile centers give a relative split. Count
    only complete high->low pairs with >=15 dB between their raw medians.
    """
    if len(values) < 12:
        return 0, None, None
    ordered = sorted(values)
    middle = len(ordered) // 2
    low = statistics.median(ordered[:middle])
    high = statistics.median(ordered[middle:])
    split = (low + high) / 2
    smoothed = [statistics.median(values[max(0,i-1):min(len(values),i+2)])
                for i in range(len(values))]
    runs = []
    for value, smooth in zip(values, smoothed):
        active = smooth > split
        if not runs or runs[-1][0] != active:
            runs.append((active, []))
        runs[-1][1].append(value)
    # Short excursions cannot establish a phase. Merge equal surviving phases
    # so a one-window spike cannot manufacture an extra cycle.
    phases = []
    for active, samples in runs:
        if len(samples) < 3:
            continue
        if phases and phases[-1][0] == active:
            phases[-1][1].extend(samples)
        else:
            phases.append((active, samples.copy()))
    highs = [v for active,samples in phases if active for v in samples]
    lows = [v for active,samples in phases if not active for v in samples]
    high = statistics.median(highs) if highs else high
    low = statistics.median(lows) if lows else low
    cycles = 0
    if high-low >= 15:
        for (active, above), (next_active, below) in zip(phases, phases[1:]):
            if active and not next_active and statistics.median(above)-statistics.median(below) >= 15:
                cycles += 1
    return cycles, high, low


def verdicts(a, b, owned, auth_a, auth_b, cleanup, codes, fake=False):
    rows = []

    def row(question, passed, detail, na=False):
        rows.append((question, "N-A" if na else "PASS" if passed else "FAIL", detail))

    preflight = (has(owned, r"owned=true status=(waiting|started)\b")
                 and all(has(x, r"\[auth\] SUCCESS:") for x in (auth_a, auth_b)))
    row("Preflight: ownership and both SDK auth checks", preflight,
        evidence(owned, r"owned=(?:true|false) status=(?:waiting|started)") + "; auth A/B=" +
        "/".join("SUCCESS" if has(x, r"\[auth\] SUCCESS:") else "missing" for x in (auth_a, auth_b)))
    host = has(a, r"^Self role: host;") and has(a, r"state InMeeting:")
    if not fake:
        host &= (has(a, r"\[host\] Meetings API owned=true status=(waiting|started)")
                 and has(a, r"fresh ZAK fetched, length=[1-9][0-9]*")
                 and has(a, r"SDK (Start|Join) SDKError=0\b"))
    row("Start as host with ZAK", host, evidence(a, r"Self role: (?:host|cohost|participant|unknown); role changes: [0-9]+").rstrip())
    counter = has(a, r"^Subscribe-user: Omaroom-B; counter user=[0-9]+ name=Omaroom-B decoded=(?:[2-9]|[1-9][0-9]+)\b")
    counter &= has(a, r"^Subscribe-user: Omaroom-B; counter .* advanced=[1-9][0-9]* gaps=[0-9]+ backwards=0$")
    counter_line = evidence(a, r"Subscribe-user: Omaroom-B; counter user=[0-9]+ name=Omaroom-B decoded=[0-9]+ undecoded=[0-9]+ first=-?[0-9]+ last=-?[0-9]+ advanced=[0-9]+ gaps=[0-9]+ backwards=[0-9]+")
    permission = (not has(a, r"RequestLocalRecordingPrivilege|onLocalRecordingPrivilegeRequestStatus")
                  and has(a, r"Video by permission: ungranted=0 granted=[1-9][0-9]* unknown=0 recording-active=[1-9][0-9]*"))
    if not fake:
        permission &= all(has(a, rf"\b{call} SDKError=0\b") for call in ("CanStartRawRecording", "StartRawRecording"))
        permission &= not has(a, r"\b(?:CanStartRawRecording|StartRawRecording) SDKError=12\b")
    row("Host raw video without a prompt", host and permission,
        evidence(a, r"Video by permission: ungranted=[0-9]+ granted=[0-9]+ unknown=[0-9]+ recording-active=[0-9]+") +
        "; permission request/callback=" + ("present" if has(a, r"RequestLocalRecordingPrivilege|onLocalRecordingPrivilegeRequestStatus") else "absent"))
    row("A receives B's frames and decodes the counter", counter, counter_line)
    camera = has(b, r"Virtual camera frames sent: [1-9][0-9]*;")
    if not fake:
        camera &= all(has(b, p) for p in (r"setExternalVideoSource SDKError=0\b", r"UnmuteVideo \(virtual camera\) SDKError=0\b", r"virtual camera onStartSend", r"sendVideoFrame SDKError=0 sent=[1-9][0-9]*"))
        camera &= camera_send_recovered(b)
    row("Virtual camera send (B)", camera, evidence(b, r"Virtual camera frames sent: [0-9]+"))
    ids = set(re.findall(r"counter user=([0-9]+) name=Omaroom-B\b", a))
    source = "synthetic" if fake else "per-user-pcm"
    values = []
    if len(ids) == 1:
        user = next(iter(ids))
        values = [float(rms) for rms in re.findall(rf"\[audio-levels\] user={user} rms_dbfs=(-?[0-9]+(?:\.[0-9]+)?) peak_dbfs=-?[0-9]+(?:\.[0-9]+)? source={source}\b", a)]
    cycles, high, low = audio_phases(values)
    tone_sent = has(b, r"virtual mic send SDKError=0 sent=[1-9][0-9]*\b")
    medians = (f"high median={high:.1f} dBFS; low median={low:.1f} dBFS; contrast={high-low:.1f} dB"
               if high is not None else "phase medians unavailable (insufficient PCM)")
    row("Audio levels", cycles >= 2 and tone_sent,
        f"B PCM high-to-low cycles={cycles}; {medians}; tone sent={tone_sent}" + (" (synthetic)" if fake else ""))
    share = has(a, r"Share test frames sent: [1-9][0-9]*;") and has(a, r"share onStartSend")
    if not fake:
        share &= has(a, r"setExternalShareSource SDKError=0\b") and (
            has(a, r"share sendShareFrame SDKError=0(?: \(SDKERR_SUCCESS\))? [0-9]+x[0-9]+ sent=[1-9][0-9]*")
            or has(a, r"Share test frames sent: [1-9][0-9]*; received test-pattern share frames: [1-9][0-9]*"))
        share &= not has(a, r"share sendShareFrame SDKError=[1-9][0-9]*\b|onFailedToStartShare")
    row("Share send", share, evidence(a, r"Share test frames sent: [0-9]+") + "; " +
        evidence(a, r"share onStartSend") + (" (fake loopback)" if fake else "; " + evidence(a, r"Share test frames sent: [0-9]+; received test-pattern share frames: [0-9]+")))
    waiting = (has(a, r"Waiting room: seen=[1-9][0-9]* admitted=[1-9][0-9]*")
               and has(b, r"state InMeeting:")
               and has(a, r"AdmitToMeeting SDKError=0\b")
               and not has(a, r"AdmitToMeeting SDKError=[1-9][0-9]*\b"))
    if not fake:
        waiting &= has(a, r"onWaitingRoomUserJoin userID=[0-9]+ name=Omaroom-B\b[\s\S]*AdmitToMeeting SDKError=0\b")
    no_waiting = (has(a, r"waiting room supported=(true|false) on-entry=false")
                  and has(b, r"state InMeeting:") and not has(b, r"state InWaitingRoom:"))
    row("Waiting room admit", waiting, evidence(a, r"Waiting room: seen=[0-9]+ admitted=[0-9]+") +
        ("; on-entry=false; B entered directly" if no_waiting else "; B InMeeting=" + str(has(b, r"state InMeeting:"))), no_waiting)
    states = re.findall(r"smart_summary state=([A-Za-z]+)\b", "\n".join(line for line in a.splitlines() if "event=onMeetingStatusChanged" not in line))
    # Cleanup reports Unavailable; the last meaningful state must be Started.
    meaningful = [s for s in states if s != "Unavailable"]
    ai = bool(meaningful and meaningful[-1] == "Started")
    ai_na = bool(meaningful and meaningful[-1] == "NotSupported")
    known = {"Started", "SupportedButDisabled", "EnabledButNotStarted", "NotSupported", "FailedToStart", "Unavailable", "Unknown"}
    safe_states = list(dict.fromkeys(s for s in states if s in known))
    row("AI Companion smart-summary state", ai, "smart_summary states: " + (" -> ".join(safe_states) or "none observed"), ai_na)
    end = (has(a, r"Leave\(END_MEETING\) SDKError=0\b") and has(a, r"ended for all: yes")
           and has(b, r"state Ended:") and not has(b, r"local-leave:|SDK Leave(?:\(| SDKError)"))
    end &= (has(b, r"fake peer: host ended the meeting") if fake else has(b, r"onMeetingStatusChanged MeetingStatus=7 result=2\b"))
    row("End for all", end, evidence(a, r"Leave\(END_MEETING\) SDKError=[0-9]+") + "; " +
        (evidence(b, r"fake peer: host ended the meeting") if fake else evidence(b, r"onMeetingStatusChanged MeetingStatus=7 result=[0-9]+")) +
        "; B local leave=" + str(has(b, r"local-leave:|SDK Leave(?:\(| SDKError)")))
    clean = codes.get("cleanup") == 0 and has(cleanup, r"owned=true status=waiting\b")
    row("Cleanup", clean, evidence(cleanup, r"owned=(?:true|false) status=(?:waiting|started)") + "; both child processes reaped")
    # Exit 1 is a completed diagnostic with a failed capability verdict (e.g. no PCM),
    # not a process crash. Keep signals/timeouts and incomplete teardown failures here.
    bad_b_errors = [line for line in b.splitlines() if "error: " in line and not
                    re.search(r"error: createRenderer SDK error=12$", line)]
    processes = (codes.get("a") in (0, 1) and codes.get("b") in (0, 1) and not bad_b_errors
                 and all(codes.get(k) == 0 for k in ("owned", "auth-a", "auth-b"))
                 and all(has(log, r"state Ended:") and has(log, r"Join timeout: no; interrupted: no") for log in (a, b)))
    row("Two processes complete", processes, "exit A=" + str(codes.get("a", "not run")) + "; B=" + str(codes.get("b", "not run")) + "; unexpected B errors=" + str(len(bad_b_errors)))
    return rows


class Runner:
    def __init__(self, args, out):
        self.args, self.out = args, out
        self.children = []
        self.files = []
        self.codes = {}
        self.binary = Path(os.environ.get("ZC_SPIKE", str(ROOT / "build/tools/zc-spike"))).resolve()
        self.common = ["--fake", "--fake-peer-dir", str(out / "peer")] if args.fake else []
        self.env = dict(os.environ)
        self.env.pop("LD_LIBRARY_PATH", None)

    def start(self, key, options):
        # Private output directories; no shell, no command echo, no tokens in args.
        work = self.out / key
        work.mkdir()
        file = (self.out / (key + ".log")).open("w")
        self.files.append(file)
        child = subprocess.Popen([str(self.binary), *self.common, *options], cwd=work,
                                 stdout=file, stderr=subprocess.STDOUT, env=self.env,
                                 start_new_session=True)
        self.children.append((key, child))
        return child

    def read(self, key):
        path = self.out / (key + ".log")
        return path.read_text(errors="replace") if path.exists() else ""

    def wait(self, key, child, seconds):
        try:
            result = child.wait(timeout=seconds)
        except subprocess.TimeoutExpired:
            self.stop(child)
            result = 124
        self.codes[key] = result
        return result

    @staticmethod
    def stop(child):
        if child.poll() is None:
            try:
                os.killpg(child.pid, signal.SIGINT)
            except ProcessLookupError:
                child.wait()
                return
            try:
                child.wait(timeout=10)
            except subprocess.TimeoutExpired:
                os.killpg(child.pid, signal.SIGKILL)
                child.wait()

    def check(self, key, options):
        return self.wait(key, self.start(key, options), 45) == 0

    def run(self):
        (self.out / "peer").mkdir()
        try:
            if not self.check("owned", ["--owned", self.args.meeting]):
                return
            if not has(self.read("owned"), r"owned=true status=(waiting|started)\b"):
                return
            for role in ("a", "b"):
                if not self.check("auth-" + role, ["--auth-only", "--seconds", "30", "--sdk-data-dir", "omaroom-" + role]):
                    return
                if not has(self.read("auth-" + role), r"\[auth\] SUCCESS:"):
                    return
            a = self.start("a", ["--meeting", self.args.meeting, "--seconds", str(self.args.seconds), "--name", "Omaroom-A", "--host", "--audio-levels", "--enable-ai", "--share-test", "--admit-all", "--end-for-all", "--subscribe-user", "Omaroom-B", "--sdk-data-dir", "omaroom-a"])
            deadline = time.monotonic() + 75
            while not has(self.read("a"), r"state InMeeting:"):
                if a.poll() is not None or time.monotonic() >= deadline:
                    self.stop(a)
                    self.codes["a"] = a.returncode if a.returncode else 124
                    return
                time.sleep(0.1)
            b = self.start("b", ["--meeting", self.args.meeting, "--seconds", str(min(86400, self.args.seconds + 450)), "--name", "Omaroom-B", "--virtual-camera", "--virtual-mic-tone", "--sdk-data-dir", "omaroom-b"])
            self.wait("a", a, self.args.seconds + 30)
            self.wait("b", b, 30)
        finally:
            for key, child in self.children:
                self.stop(child)
                self.codes.setdefault(key, child.returncode)
            # Read-only status check even on failure; never starts an OAuth login.
            try:
                self.check("cleanup", ["--owned", self.args.meeting])
            finally:
                for file in self.files:
                    file.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--meeting", required=True)
    parser.add_argument("--seconds", type=int, default=150)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--fake", action="store_true")
    args = parser.parse_args()
    if not re.fullmatch(r"[0-9]+", args.meeting):
        parser.error("--meeting must contain digits only")
    if not 6 <= args.seconds <= 85950:
        parser.error("--seconds must be 6..85950 (AI action occurs at +5 s)")
    os.umask(0o077)
    out = (args.out or ROOT / "build/spike" / (time.strftime("e2e-%Y%m%d-%H%M%S") + f"-{time.time_ns() % 1000000000:09d}")).resolve()
    if out.exists() and any(out.iterdir()):
        parser.error("--out must be new or empty; refusing stale evidence")
    out.mkdir(parents=True, exist_ok=True)
    runner = Runner(args, out)
    if not runner.binary.is_file() or not os.access(runner.binary, os.X_OK):
        parser.error("zc-spike not found; build first or set ZC_SPIKE to its absolute path")

    def interrupted(signum, _frame):
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        raise InterruptedError(signum)

    signal.signal(signal.SIGINT, interrupted)
    signal.signal(signal.SIGTERM, interrupted)
    failed = False
    try:
        runner.run()
    except (OSError, InterruptedError):
        # Exception text may include sensitive user-supplied paths; never echo it.
        print("Runner interrupted or unable to execute a child; inspect private logs.")
        failed = True
    rows = verdicts(*(runner.read(k) for k in ("a", "b", "owned", "auth-a", "auth-b", "cleanup")), runner.codes, args.fake)
    print("Synthetic fake-client run; does not establish Zoom behavior." if args.fake else "Live SDK run.")
    print("| Question | Verdict | Evidence (a.log, b.log and preflight/cleanup logs) |")
    print("|---|---|---|")
    for question, verdict, detail in rows:
        print(f"| {question} | {verdict} | {detail} |")
    return int(failed or any(row[1] == "FAIL" for row in rows))


if __name__ == "__main__":
    raise SystemExit(main())
