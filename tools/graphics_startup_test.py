#!/usr/bin/env python3
"""Real renderer startup, fake SDK, isolated config; never joins a meeting."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

if not os.environ.get('WAYLAND_DISPLAY'):
    print('No Wayland display available for real renderer startup')
    sys.exit(77)

with tempfile.TemporaryDirectory(prefix='omaroom-graphics-') as tmp:
    for name, setting, override, fail_vulkan, expected, source in (
        ('default', None, None, False, 'vulkan', 'default'),
        ('setting', 'opengl', None, False, 'opengl', 'setting'),
        ('auto', 'auto', None, False, 'vulkan', 'setting'),
        ('override', 'opengl', 'vulkan', False, 'vulkan', 'env'),
        ('fallback', 'vulkan', None, True, 'opengl', 'setting'),
        ('fallback-gl', 'opengl', None, False, 'vulkan', 'setting'),
        ('both-fail', 'vulkan', None, True, None, 'setting'),
    ):
        root = Path(tmp) / name
        config = root / 'config' / 'omaroom'
        config.mkdir(parents=True)
        if setting:
            (config / 'settings.ini').write_text(f'[media]\ngraphicsBackend={setting}\n')
        env = os.environ.copy()
        for key in ('QSG_RHI_BACKEND', 'QT_QUICK_BACKEND', 'OMAROOM_GRAPHICS_RETRY_SOURCE',
                    'VK_DRIVER_FILES', 'VK_ICD_FILENAMES', '__EGL_VENDOR_LIBRARY_FILENAMES'):
            env.pop(key, None)
        env.update(XDG_CONFIG_HOME=str(root / 'config'), XDG_STATE_HOME=str(root / 'state'),
                   QT_QPA_PLATFORM='wayland', QT_NO_GLIB='1', QT_IM_MODULE='compose',
                   OMAROOM_PERF_EXIT_MS='700')
        if override:
            env['QSG_RHI_BACKEND'] = override
        if fail_vulkan:
            env['VK_DRIVER_FILES'] = str(root / 'missing-vulkan-driver.json')
        if name in ('fallback-gl', 'both-fail'):
            env['__EGL_VENDOR_LIBRARY_FILENAMES'] = str(root / 'missing-egl-vendor.json')
        result = subprocess.run([sys.argv[1], '--fake'], env=env, capture_output=True, timeout=20)
        if name == 'both-fail':
            assert result.returncode == 1, result.stderr.decode(errors='replace')
            assert 'backend=opengl fallback=none' in result.stderr.decode(errors='replace')
            print('both-fail: bounded exit after one retry')
            continue
        assert result.returncode == 0, f'{name}: exit={result.returncode}\n{result.stderr.decode(errors="replace")}'
        logs = '\n'.join(p.read_text() for p in (root / 'state' / 'omaroom' / 'logs').glob('*.log'))
        renderer = re.search(rf'\[render\] backend={expected} source={source} loop=basic gpu=([^\n]+)', logs)
        assert renderer, (name, logs)
        assert 'Join/Start sent' not in logs
        if name == 'fallback-gl':
            assert '[render-error] backend=opengl fallback=vulkan' in logs, logs
        if fail_vulkan:
            assert '[render-error] backend=vulkan fallback=opengl' in logs, logs
            assert 'graphicsBackend=vulkan' in (config / 'settings.ini').read_text()
        print(f'{name}: {expected}, source={source}, gpu={renderer[1]}')
