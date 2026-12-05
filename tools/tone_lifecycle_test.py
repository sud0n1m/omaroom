"""Exercise the actual spike Join and Start paths, offline, starting muted."""
import subprocess
import sys
import tempfile

for mode in ([], ["--host"], ["--host", "--end-for-all"]):
    with tempfile.TemporaryDirectory(prefix="zc-tone-lifecycle-") as work:
        run = subprocess.run([sys.argv[1], "--fake", "--virtual-mic-tone", "--seconds", "1", *mode],
                             cwd=work, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             timeout=15)
        log = run.stdout
        assert run.returncode == 0, log
        markers = ["self host muted", "virtual mic onMicInitialize", "requesting UnMuteAudio",
                   "UnMuteAudio (self) SDKError=0", "virtual mic onMicStartSend",
                   "virtual mic tone streaming (fake)", "virtual mic send SDKError=0 sent=1 ",
                   "requesting MuteAudio", "MuteAudio (self) SDKError=0", "state Leaving:", "state Ended:"]
        cursor = 0
        for marker in markers:
            found = log.find(marker, cursor)
            assert found >= 0, f"{mode}: missing/out-of-order {marker}\n{log}"
            cursor = found + len(marker)
        assert log.count("virtual mic tone streaming (fake)") == 1, log
        assert log.count("requesting UnMuteAudio") == 1, log
        assert "Virtual mic: start-send=yes; tone streaming=yes" in log, log
print("Join, Start and host-end: initial mute -> connected/initialized -> explicit unmute -> send -> re-mute -> exit")
