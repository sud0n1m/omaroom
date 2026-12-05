#!/usr/bin/env python3
import datetime as dt
import os
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch
import time_to_meeting as ttm


class ParserTest(unittest.TestCase):
    def test_phases_and_duplicates(self):
        text = """2026-09-27 12:00:00.123 [ttm] process_ms=0 launch_ms=43 epoch_ms=123456 phase=process start
unrelated SDK line
2026-09-27 12:00:00.150 [ttm] process_ms=27 launch_ms=70 epoch_ms=123483 phase=Qt app created
[ttm] process_ms=100 launch_ms=143 epoch_ms=123556 phase=first remote video frame
[ttm] process_ms=101 launch_ms=144 epoch_ms=123557 phase=first remote video frame
[ttm] process_ms=not-a-number launch_ms=50 epoch_ms=1 phase=audio connected
[ttm] process_ms=10 launch_ms=2 epoch_ms=3 phase=first self frame
[ttm] process_ms=10 launch_ms=12 epoch_ms=3 phase=unknown
"""
        result = ttm.parse_log(text)
        self.assertEqual(len(result), 3)
        self.assertEqual(result["first remote video frame"]["launch_ms"], 143)
        self.assertEqual(result["Qt app created"]["process_ms"], 27)
        self.assertNotIn("audio connected", result)

    def test_medians_do_not_turn_timeouts_into_zeroes(self):
        trials = [{"phases": {"audio connected": {"launch_ms": ms}}} for ms in (800, 200, 600)]
        trials.append({"phases": {}})
        result = ttm.summarize(trials)
        self.assertEqual(result["audio connected"], {"samples": 3, "missing": 1,
                         "median_ms": 600, "min_ms": 200, "max_ms": 800})
        self.assertIsNone(result["first remote video frame"]["median_ms"])

    def test_native_exact_name_timestamp_and_departure(self):
        stamp = "2026-09-27 12:00:01.123"
        epoch = int(dt.datetime.strptime(stamp, "%Y-%m-%d %H:%M:%S.%f").timestamp() * 1000)
        row = stamp + " [spike] participants 2 | 1:TTM Host self host muted video | 2:Native User unmuted video"
        self.assertEqual(ttm.participant_join(row, "Native User", epoch - 123)["launch_ms"], 123)
        self.assertIsNone(ttm.participant_join(row, "Native", epoch - 123))
        self.assertIsNone(ttm.participant_join(row, "Native User", epoch + 1))
        self.assertTrue(ttm.participant_present(row, "Native User"))
        self.assertFalse(ttm.participant_present(row + "\n" + stamp + " [spike] participants 1 | 1:TTM Host self host muted video", "Native User"))
        self.assertIsNone(ttm.participant_present("SDK log only", "Native User"))

    def test_private_exclusive_marker(self):
        with tempfile.TemporaryDirectory() as root:
            path = ttm.write_marker(Path(root), 1234567)
            self.assertEqual(path.read_text(), "1234567\n")
            self.assertEqual(path.stat().st_mode & 0o777, 0o600)
            with self.assertRaises(FileExistsError):
                ttm.write_marker(Path(root), 8)
            path.unlink()
            path.symlink_to(Path(root) / "other")
            with self.assertRaises(FileExistsError):
                ttm.write_marker(Path(root), 9)


class SettleTest(unittest.TestCase):
    host = "2026-09-27 12:00:00.000 [spike] participants 1 | 1:TTM Host self host muted video\n"

    def test_lingering_native_and_duplicate_omaroom_departures(self):
        for name, delay in (("Native User", 10), ("Alex", 30)):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as root:
                log = Path(root) / "host.log"
                lingering = self.host.rstrip() + f" | 2:{name} cohost muted video | 3:{name} cohost muted video\n"
                log.write_text(self.host + lingering)
                elapsed, sleeps = [0], []

                def sleep(seconds):
                    sleeps.append(seconds)
                    elapsed[0] += seconds
                    with log.open("a") as stream:
                        if elapsed[0] >= delay:
                            stream.write(self.host)
                        else:
                            # One duplicate departed, but another still lingers.
                            stream.write(self.host.rstrip() + f" | 3:{name} cohost muted video\n")

                with patch.object(ttm.time, "monotonic", side_effect=lambda: elapsed[0]), \
                     patch.object(ttm.time, "sleep", side_effect=sleep), patch("sys.stderr"):
                    ttm.wait_for_departure(log, name, 120)
                self.assertEqual(elapsed[0], delay)
                self.assertEqual(sleeps, [2] * (delay // 2))

    def test_clear_snapshot_needs_no_wait(self):
        with tempfile.TemporaryDirectory() as root:
            log = Path(root) / "host.log"
            log.write_text(self.host)
            with patch.object(ttm.time, "sleep") as sleep:
                ttm.wait_for_departure(log, "Alex", 120)
            sleep.assert_not_called()

    def test_timeout_for_present_or_unknown_snapshot(self):
        for contents in (None, "SDK log only\n", self.host.rstrip() + " | 2:Alex cohost muted video\n"):
            with self.subTest(contents=contents), tempfile.TemporaryDirectory() as root:
                log = Path(root) / "host.log"
                if contents is not None:
                    log.write_text(contents)
                elapsed, sleeps = [0], []

                def sleep(seconds):
                    sleeps.append(seconds)
                    elapsed[0] += seconds

                with patch.object(ttm.time, "monotonic", side_effect=lambda: elapsed[0]), \
                     patch.object(ttm.time, "sleep", side_effect=sleep), patch("sys.stderr"):
                    with self.assertRaisesRegex(RuntimeError, "within 5 s.*--settle-timeout"):
                        ttm.wait_for_departure(log, "Alex", 5)
                self.assertEqual(sleeps, [2, 2, 1])

    def test_both_modes_settle_after_kill_before_launch(self):
        for native in (False, True):
            with self.subTest(native=native):
                args = SimpleNamespace(native=native, participant_log=Path("host.log"),
                                       participant_name="Alex", settle_timeout=42)
                calls = Mock()
                with patch.object(ttm, "stop_client", calls.stop), \
                     patch.object(ttm, "wait_for_departure", calls.settle), \
                     patch.object(ttm.subprocess, "Popen") as launch, \
                     patch.object(ttm.time, "time_ns") as epoch:
                    calls.settle.side_effect = RuntimeError("still settling")
                    with self.assertRaisesRegex(RuntimeError, "still settling"):
                        ttm.trial(args, "unused", Path("unused"))
                    self.assertEqual(calls.mock_calls, [unittest.mock.call.stop(native),
                        unittest.mock.call.settle(Path("host.log"), "Alex", 42)])
                    launch.assert_not_called()
                    epoch.assert_not_called()


if __name__ == "__main__":
    unittest.main()
