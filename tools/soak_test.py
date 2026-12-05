import sys
sys.dont_write_bytecode = True
import unittest
from soak import assess

class SoakTest(unittest.TestCase):
    def test_threshold_and_errors(self):
        data = dict(exit_code=0, sample_seconds=600, samples=[dict(seconds=t, rss_mib=100) for t in range(10,601,10)])
        self.assertFalse(assess(data, '[state] In meeting:', 600)[0])
        data['samples'][0]['rss_mib'] = 900 # warmup is excluded
        self.assertFalse(assess(data, 'In meeting:', 600)[0])
        data['samples'][-1]['rss_mib'] = 110
        self.assertFalse(assess(data, 'In meeting:', 600)[0])
        data['samples'][-1]['rss_mib'] = 111
        self.assertIn('RSS grew', assess(data, 'In meeting:', 600)[0][0])
        self.assertIn('event log contains [error]', assess(data, 'In meeting: [error] failure', 600)[0])
        data['sample_seconds'] = 50
        self.assertIn('app exited early or unsuccessfully', assess(data, '', 600)[0])

if __name__ == '__main__':
    unittest.main()
