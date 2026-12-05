"""Private PipeWire server only; never attaches to the desktop audio graph."""
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile
import time

with tempfile.TemporaryDirectory(prefix='omaroom-pw-') as folder:
    root = Path(folder)
    config = root / 'pipewire.conf'
    server_config = '''
context.properties = { core.daemon = true core.name = reliability-pipewire }
context.spa-libs = { support.* = support/libspa-support audio.convert.* = audioconvert/libspa-audioconvert }
context.modules = [
 { name = libpipewire-module-protocol-native }
 { name = libpipewire-module-access args = { access.force = unrestricted } }
 { name = libpipewire-module-spa-node-factory }
 { name = libpipewire-module-client-node }
 { name = libpipewire-module-adapter }
]
context.objects = [
 { factory = adapter args = {
   factory.name = support.null-audio-sink node.name = reliability-source
   media.class = Audio/Source audio.rate = 48000 audio.channels = 1 audio.position = [ MONO ]
   adapter.auto-port-config = { mode = dsp monitor = true position = preserve }
 } }
]
'''
    if '--rate-less' in sys.argv[2:]:
        # BlueZ exposes the AirPods microphone through this kind of loopback:
        # channels and position are advertised, but no fixed sample rate.
        server_config = server_config.replace('node.name = reliability-source',
                                              'node.name = upstream-source')
        server_config = server_config.replace(' { name = libpipewire-module-adapter }', '''
 { name = libpipewire-module-adapter }
 { name = libpipewire-module-loopback args = {
   audio.position = [ MONO ]
   capture.props = { target.object = upstream-source }
   playback.props = { node.name = reliability-source media.class = Audio/Source }
 } }
''')
    config.write_text(server_config)
    env = dict(os.environ, XDG_RUNTIME_DIR=folder, PIPEWIRE_RUNTIME_DIR=folder,
               PIPEWIRE_REMOTE='reliability-pipewire')
    def server():
        process = subprocess.Popen(['pipewire', '-c', str(config)], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        deadline = time.monotonic() + 3
        while not (root / 'reliability-pipewire').exists():
            if process.poll() is not None or time.monotonic() > deadline:
                process.terminate()
                raise RuntimeError(process.communicate()[1].decode())
            time.sleep(.02)
        return process
    daemon = server()
    probe = None
    try:
        probe = subprocess.Popen([sys.argv[1]], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0)
        def expect(text):
            if not select.select([probe.stdout], [], [], 12)[0]:
                raise RuntimeError('probe timed out: ' + text)
            line = probe.stdout.readline().decode().strip()
            if line != text:
                raise RuntimeError(f'expected {text}, got {line}: ' + probe.stderr.read().decode())
        expect('READY')
        daemon.terminate(); daemon.wait(timeout=3)
        errors = daemon.stderr.read().decode()
        if errors: print(errors, file=sys.stderr)
        expect('REMOVED')
        daemon = server()
        expect('RECOVERED')
        assert probe.wait(timeout=3) == 0
    finally:
        if probe and probe.poll() is None: probe.kill(); probe.wait()
        daemon.terminate(); daemon.wait(timeout=3)
        errors = daemon.stderr.read().decode()
        if errors: print(errors, file=sys.stderr)
