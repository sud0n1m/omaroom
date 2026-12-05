import unittest
from video_smoothness import assess, probe_deadline, guest_failure, JOIN_STAGGER_SECONDS

class VerdictTest(unittest.TestCase):
    def test_deadlines(self):
        self.assertEqual(probe_deadline(100, 60, 150), 325)
        self.assertEqual(probe_deadline(100 + 2*JOIN_STAGGER_SECONDS, 60, 150), 341)
        self.assertEqual(probe_deadline(100, 0, 30), 145)

    def test_safe_guest_failure(self):
        reason = guest_failure("guest 3", 1, "secret=never-show-this Join timeout: yes")
        self.assertIn("guest 3: join timeout", reason)
        self.assertNotIn("never-show-this", reason)

    def test_missing(self):
        self.assertFalse(assess('',30,1)['passed'])
    def test_capped_and_loss(self):
        text=(' [perf-stream] user=2 kind=video delivered_fps=30 uploaded_fps=30 interval_max_ms=40 decoded=150 dropped=0\n'
              ' [perf-window] rendered_fps=30 render_p95_ms=2 frame_p95_ms=34\n')*3
        self.assertTrue(assess(text,30,1)['passed'])
        for bad in (text.replace('uploaded_fps=30','uploaded_fps=15'),
                    text.replace('dropped=0','dropped=10'),
                    text+' [gui-stall] late_ms=150\n',
                    text.replace('decoded=150','decoded=0')):
            self.assertFalse(assess(bad,30,1)['passed'])
        loss = assess(text.replace('dropped=0', 'dropped=10'), 30, 1)
        self.assertIn('counter loss >2%', loss['failures'])
        self.assertNotIn('delivery gap >200ms', loss['failures'])
        gap = assess(text.replace('interval_max_ms=40', 'interval_max_ms=201'), 30, 1)
        self.assertIn('delivery gap >200ms', gap['failures'])
        self.assertNotIn('counter loss >2%', gap['failures'])
        self.assertFalse(assess(text,30,2)['passed'])
        self.assertFalse(assess(text,30,1,60)['passed'])

if __name__=='__main__': unittest.main()
