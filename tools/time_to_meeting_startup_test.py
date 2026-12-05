#!/usr/bin/env python3
"""Production entry-point/one-shot marker check. Always --fake; never OAuth."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from time_to_meeting import parse_log, write_marker

binary = sys.argv[1]
with tempfile.TemporaryDirectory(prefix="omaroom-ttm-") as directory:
    root = Path(directory)
    runtime = root / "runtime"
    runtime.mkdir(mode=0o700)
    for link in (False, True):
        state = root / ("link" if link else "demo")
        env = os.environ.copy()
        env.pop("OMAROOM_LAUNCH_EPOCH_MS", None)
        env.update(XDG_CONFIG_HOME=str(root / "config"), XDG_STATE_HOME=str(state),
                   XDG_RUNTIME_DIR=str(runtime), QT_QPA_PLATFORM="offscreen",
                   QT_QUICK_BACKEND="software", OMAROOM_PERF_EXIT_MS="1500", QT_IM_MODULE="compose")
        # Migration fixture: exercise the real startup path with legacy state.
        legacy = state / "omazoom/logs"
        legacy.mkdir(parents=True)
        (legacy / "historical.log").write_text("sentinel")
        epoch = time.time_ns() // 1_000_000 - 75
        marker = write_marker(runtime, epoch)
        command = [binary, "--fake", "zoommtg://zoom.us/join?confno=123456789&pwd=secret" if link else "--auto-join"]
        result = subprocess.run(command, env=env, text=True, capture_output=True, timeout=10)
        assert result.returncode == 0, result.stderr
        assert not marker.exists(), "launch marker not consumed"
        text = (state / "omaroom/logs/latest").read_text()
        assert not (state / "omazoom").exists()
        assert (state / "omaroom/logs/historical.log").read_text() == "sentinel"
        assert "[migration] Moved legacy state directory to omaroom" in text
        assert "[render] backend=software source=" in text
        assert "loop=basic gpu=none" in text
        phases = parse_log(text)
        assert "Qt app created" in phases and "window first frame shown" in phases, text
        assert "SDK initialized" in phases and "SDK authenticated (Ready)" in phases, text
        assert phases["process start"]["epoch_ms"] - phases["process start"]["launch_ms"] == epoch
        assert text.count("[ttm]") == len(phases), "duplicate or malformed phase"
        assert "secret" not in text, "link passcode leaked"
        if link:
            assert "URL parsed" in phases, text
            assert "Join/Start sent" not in phases, "signed-out URL launched a meeting"
            assert "In meeting" not in phases
        else:
            for phase in ("Join/Start sent", "In meeting", "audio connected", "first remote video frame", "first self frame"):
                assert phase in phases, text
print("Fake startup phases, one-shot marker, and signed-out link prefill passed")
