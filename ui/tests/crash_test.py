import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
with tempfile.TemporaryDirectory(prefix='omaroom-crash-') as tmp:
    path = Path(tmp) / 'omaroom.log'
    result = subprocess.run([sys.argv[1], str(path)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=5)
    assert result.returncode == -signal.SIGABRT, result.returncode
    crashes = list(Path(tmp).glob('crash-*.txt'))
    assert len(crashes) == 1
    text = crashes[0].read_text()
    assert text.startswith('signal=6 SDK state=5 result=2 UI state=5\n'), text
    assert len(text.splitlines()) == 51
    assert 'record-10 ' not in text and 'record-11 ' in text and 'record-60 ' in text
    assert 'DO_NOT_LEAK' not in text and 'HIDDEN' not in text
    assert crashes[0].stat().st_mode & 0o777 == 0o600
    assert 'record-60 ' in path.read_text()
    print('SDK-thread SIGABRT: last 50 redacted records and state saved; event log retained')
