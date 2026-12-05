#!/usr/bin/env python3
import contextlib
from datetime import datetime
import io
import json
from pathlib import Path
import tempfile
import unittest
import logreview as review

FIXTURES = Path(__file__).parent / 'fixtures'


class ReviewTest(unittest.TestCase):
    def test_smoothness(self):
        events = [dict(tag='perf-stream', message=f'user=2 kind=video delivered_fps={fps} uploaded_fps=15 interval_max_ms=85 decoded=100 dropped=5 duplicated=2 unread=3 capped=10') for fps in (20,30,40)]
        events += [dict(tag='gui-stall', message='late_ms=123'), dict(tag='perf-window', message='rendered_fps=30 render_p95_ms=2 frame_p95_ms=34')]
        summary = review.smoothness(events)
        self.assertEqual(summary['stall_count'],1)
        self.assertEqual(summary['streams'][0]['fps_p50'],30)
        self.assertAlmostEqual(summary['streams'][0]['dropped_pct'],100*15/309)
        self.assertEqual(summary['streams'][0]['unread'],9)
        self.assertEqual(review.smoothness([])['render_p95_ms'],None)

    def test_playout_comparison(self):
        summary = review.smoothness([dict(tag='perf-stream', message=
            'user=2 kind=video interval_p95_ms=67 ts_samples=150 ts_interval_p95_ms=34 '
            'arrival_ts_jitter_p95_ms=34 presented_samples=145 presented_interval_p95_ms=33.33 target_delay_ms=34 ts_rate=1.001')])
        timing = summary['streams'][0]['timing']
        self.assertEqual(timing['interval_p95_ms_median'], 67)
        self.assertEqual(timing['presented_interval_p95_ms_median'], 33.33)
        self.assertEqual(timing['target_delay_ms_max'], 34)
        legacy = review.smoothness([dict(tag='perf-stream', message='user=2 kind=video')])
        self.assertIsNone(legacy['streams'][0]['timing']['presented_interval_p95_ms_median'])

    def test_video_pauses_and_gaps(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'video.log'
            path.write_text('2026-09-28 10:00:00 [video-activity] suspended reason=input-idle\n'
                            '2026-09-28 10:00:02 [video-activity] resumed reason=input-idle pause_ms=2000\n'
                            '2026-09-28 10:00:03 [frame-gap] user=2 kind=share gap_ms=1500\n'
                            '2026-09-28 10:00:04 [video-activity] suspended\n')
            session = review.parse(path)[0]
            self.assertEqual(session['pauses_by_reason']['input-idle']['duration_ms'], 2000)
            self.assertEqual(session['pauses_by_reason']['unknown']['unfinished'], 1)
            self.assertEqual(session['frame_gaps'], [dict(user=2, kind='share', gap_ms=1500)])
            self.assertIn('input-idle: 1 pauses', review.markdown([session]))
            self.assertIn('gap_ms=1500', review.markdown([session]))

    def test_compare_backends(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'backends.log'
            path.write_text('[app] Omaroom starting, fake backend\n'
                            '[render] backend=vulkan source=default loop=basic gpu=Intel\n'
                            '[perf-window] rendered_fps=28 frame_p95_ms=50\n'
                            '[perf-cpu] seconds=5 process_pct=40\n'
                            '[perf-cpu] seconds=10 process_pct=70\n'
                            '[gui-stall] late_ms=250\n'
                            '[frame-gap] user=2 kind=share gap_ms=1500\n'
                            '[app] Omaroom starting, fake backend\n'
                            '[render] backend=opengl source=setting loop=basic gpu=Intel\n'
                            '[perf-window] rendered_fps=30 frame_p95_ms=34\n'
                            '[perf-cpu] seconds=5 process_pct=45\n')
            sessions = review.parse(path)
            groups = review.group_backends(sessions)
            self.assertEqual(groups['vulkan']['stall_count'], 1)
            self.assertEqual(groups['vulkan']['max_stall_ms'], 250)
            self.assertEqual(groups['vulkan']['cpu_percent'], 60)
            self.assertEqual(groups['vulkan']['frame_gap_max_ms'], 1500)
            self.assertEqual(groups['opengl']['rendered_fps_p50'], 30)
            self.assertEqual(groups['opengl']['frame_p95_ms'], 34)
            self.assertEqual(groups['opengl']['stall_count'], 0)
            self.assertEqual(sessions[0]['backend'], 'fake')
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                review.main(['--compare-backends', str(path)])
            self.assertIn('| vulkan | 1.00 | 250.00 | 28.00 | 50.00 | 60.00 |', output.getvalue())
            self.assertIn('| opengl | 0.00 | 0.00 | 30.00 | 34.00 | 45.00 |', output.getvalue())
            unknown = review.group_backends([{'events': [{'tag': 'gui-stall', 'message': 'late_ms=120'}]}])
            self.assertIsNone(unknown['unknown']['cpu_percent'])

    def test_audio_tx(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'tx.log'
            path.write_text('[audio-tx] verdict=NotReaching\n[sdk] [audio-tx] warning preferred microphone missing\n[sdk] [audio-tx] verdict=Sending\n')
            session = review.parse(path)[0]
            self.assertEqual(len(session['timeline']), 2)
            report = review.markdown([session])
            for text in ('NotReaching', 'preferred microphone missing', 'Sending'):
                self.assertIn(text, report)

    def test_real_spike_logs(self):
        host = review.parse(FIXTURES / 'e2e-live-2026-09-25/a.log')[0]
        guest = review.parse(FIXTURES / 'e2e-live-2026-09-25/b.log')[0]
        self.assertTrue(any('InMeeting:' in e['message'] for e in host['timeline']))
        self.assertTrue(any('start-as-host' in e['message'] for e in host['timeline']))
        self.assertTrue(any(e['call'] == 'CanStartRawRecording' and e['code'] == 12
                            and e['name'] == 'SDKERR_NO_PERMISSION' for e in guest['sdk_errors']))
        self.assertGreater(len(host['media']), 0)
        self.assertEqual(host['version'], 'unknown')
        for path in (FIXTURES / 'e2e-live-2026-09-25').glob('*.log'):
            self.assertTrue(review.parse(path))

    def test_ui_sessions_rules_and_secrets(self):
        sessions = review.parse(FIXTURES / 'logreview/ui.log', True)
        self.assertEqual(len(sessions), 2)
        first, second = sessions
        self.assertEqual(first['theme'], 'Last Horizon')
        self.assertEqual(first['duration_s'], 12)
        self.assertEqual(first['sdk_errors'][0]['count'], 2)
        self.assertEqual(first['timeline'][0]['relative_s'], 1)
        self.assertEqual(first['rest_timings'][0]['elapsed_ms'], 2501)
        self.assertEqual(len(first['warnings']), 1)
        self.assertTrue(any('Share attempt' in s for s in first['findings']))
        self.assertTrue(any('Slow call' in s for s in first['findings']))
        self.assertTrue(any('Permission gate' in s for s in first['findings']))
        self.assertFalse(any('never reached In meeting' in s for s in first['findings']))
        self.assertTrue(any('never reached In meeting' in s for s in second['findings']))
        for result in (review.markdown(sessions), json.dumps(sessions)):
            for secret in ('PRIVATE', 'URLPRIVATE', 'SECRET', '12345678901'):
                self.assertNotIn(secret, result)
        self.assertIn('…8901', review.markdown(sessions))

    def test_cli_selection_dedup_json(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'current.log'
            stamp = datetime.now().strftime('%Y-%m-%d %H:%M:%S')
            path.write_text(f'{stamp} [session] backend=fake version=test\n')
            (Path(directory) / 'latest.log').symlink_to(path)
            (Path(directory) / 'old.log').write_text('2020-01-01 00:00:00 [state] Idle\n')
            for selection in ('--today', '--since 2h'):
                output = io.StringIO()
                with contextlib.redirect_stdout(output):
                    review.main([directory, str(path), '--json', *selection.split()])
                self.assertEqual(len(json.loads(output.getvalue())), 1)

    def test_audio_preparation_is_not_a_join(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'test.log'
            path.write_text('2026-09-26 10:00:00 [state] Connecting: authenticating\n'
                            '2026-09-26 10:00:01 [state] Ready to join: SDK audio settings ready\n')
            self.assertFalse(review.parse(path)[0]['findings'])

    def test_unknown_lines_and_successful_share(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'test.log'
            path.write_text('untimed preamble\n2026-09-26 10:00:00 [share] Capturing\n'
                            '2026-09-26 10:00:01 [sdk] share state Capturing -> Sending\n'
                            '2026-09-26 10:00:01.100 [sdk] share state Sending -> Idle\n'
                            '2026-09-26 10:00:02 [sdk] InitSDK SDKError=0\n')
            session = review.parse(path)[0]
            self.assertFalse(session['findings'])
            self.assertEqual(session['events'][0]['relative_s'], None)


class MemoryPressureTest(unittest.TestCase):
    def test_fixture(self):
        session = review.parse(Path(__file__).parent/'fixtures/logreview/memory.log')[0]
        buckets = session['memory_pressure']
        self.assertEqual(buckets['none'], dict(samples=1, gui_stalls=1, frame_gaps=0))
        self.assertEqual(buckets['some'], dict(samples=1, gui_stalls=0, frame_gaps=1))
        self.assertEqual(buckets['high'], dict(samples=1, gui_stalls=1, frame_gaps=0))
        self.assertEqual(buckets['unknown'], dict(samples=1, gui_stalls=1, frame_gaps=1))
        self.assertIn('Memory pressure', review.markdown([session]))
        self.assertEqual(session['graphics_backends']['unknown']['memory_pressure'], buckets)

    def test_untimed_and_missing(self):
        self.assertEqual(review.memory_pressure([dict(tag='gui-stall', message='late_ms=200')])['unknown']['gui_stalls'], 1)

if __name__ == '__main__':
    unittest.main()
