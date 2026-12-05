#!/usr/bin/env python3
"""Isolated app capture check; creates no device links and always reaps streams.

Build first with tools/build.sh build, then run this explicitly. It is not a
CTest test: normal offline tests should not need a running PipeWire daemon.
"""
import argparse
import json
import math
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import time


def graph():
    return json.loads(subprocess.check_output(['pw-dump']))


def check(probe, stereo, restart):
    procs = []
    name = 'OmaroomIsolatedAudioCheck'
    source_name = 'omaroom-isolated-audio-check'
    try:
        with tempfile.TemporaryDirectory(prefix='omaroom-isolated-audio-') as tmp:
            path = Path(tmp) / 'tone.f32'
            channels = 2 if stereo else 1
            with path.open('wb') as wire:
                for i in range(44100 * 10):
                    left = .1 * math.sin(2 * math.pi * 441 * i / 44100)
                    right = .2 * math.sin(2 * math.pi * 882 * i / 44100)
                    wire.write(struct.pack('<ff', left, right) if stereo else struct.pack('<f', left))

            def source():
                child = subprocess.Popen([
                    'pw-cat', '--playback', '--raw', '--format', 'f32', '--rate', '44100',
                    '--channels', str(channels), '--target', '0', '--properties',
                    '{ node.name=' + source_name + ' application.name=' + name +
                    ' node.autoconnect=false }', str(path),
                ], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
                procs.append(child)
                return child

            first = source()
            time.sleep(.3)
            capture = subprocess.Popen([str(probe), name], stdout=subprocess.PIPE,
                                       stderr=subprocess.PIPE, text=True)
            procs.append(capture)
            time.sleep(1)
            objects = graph()
            clients = {o['id'] for o in objects if o['type'] == 'PipeWire:Interface:Client'
                       and str(o.get('info', {}).get('props', {}).get('application.process.id')) == str(capture.pid)}
            nodes = {o['id'] for o in objects if o['type'] == 'PipeWire:Interface:Node'
                     and (o.get('info', {}).get('props', {}).get('node.name') == source_name
                          or o.get('info', {}).get('props', {}).get('client.id') in clients)}
            links = [o['info'] for o in objects if o['type'] == 'PipeWire:Interface:Link'
                     and (o['info']['output-node-id'] in nodes or o['info']['input-node-id'] in nodes)]
            assert links, 'No target.object links'
            assert all(link['output-node-id'] in nodes and link['input-node-id'] in nodes
                       for link in links), 'A probe linked outside its isolated graph'
            if restart:
                first.terminate()
                first.wait(timeout=3)
                time.sleep(.5)
                second = source()
                time.sleep(1)
                source()  # Two simultaneous nodes with the same app identity.
                time.sleep(1)
                second.terminate()
                second.wait(timeout=3)
            out, err = capture.communicate(timeout=8)
            assert capture.returncode == 0, (out, err)
            values = dict(re.findall(r'(\w+)=([^ ]+)', out.strip()))
            assert 'pw-cat:' in values['identity'], 'Client PID/binary resolution missing'
            assert int(values['audible_blocks']) > 300, out
            if restart:
                assert int(values['arrivals']) >= 2 and int(values['departures']) >= 1, out
            correlation = float(values['correlation'])
            ratio = float(values['left_energy']) / float(values['right_energy'])
            if stereo:
                assert abs(correlation) < .05 and .23 < ratio < .27, out
            else:
                assert correlation > .999 and .999 < ratio < 1.001, out
            return {'format': 'f32 44100 ' + ('stereo' if stereo else 'mono') + ' -> s16le 48000 stereo',
                    'restart_and_multiple_nodes': restart, 'isolated_links': len(links), **values}
    finally:
        for child in reversed(procs):
            if child.poll() is None:
                child.terminate()
                try:
                    child.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()
        # Verify removal after the server has processed client disconnects.
        time.sleep(.1)
        assert not any(o.get('info', {}).get('props', {}).get('node.name') == source_name
                       for o in graph()), 'Isolated source survived cleanup'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--probe', type=Path, default=Path('build/tools/zc-app-audio-probe'))
    args = parser.parse_args()
    print(json.dumps([check(args.probe, False, True), check(args.probe, True, False)], indent=2))


if __name__ == '__main__':
    main()
