#!/usr/bin/env python3
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import perfstat

class SamplerTest(unittest.TestCase):
    def test_render_loop_formats(self):
        threaded='frame rendered in 4ms, sync=1, render=2, swap=1'
        basic='frame rendered in 7ms, polish=1, sync=2, render=3, swap=1, perWindowFrameDelta=16'
        self.assertEqual(perfstat.frame_timings(threaded+'\n'+basic),[('4','1','2','1'),('7','2','3','1')])

    def test_dead_target_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            target=subprocess.Popen(['sleep','0.4'])
            try:
                output=Path(folder)/'sample.json'
                run=subprocess.run([sys.executable,str(Path(perfstat.__file__)),
                    '--pid',str(target.pid),'--warmup','0','--seconds','1','--interval','.05',
                    '--quiet-render','--output',str(output)],capture_output=True,text=True)
                self.assertNotEqual(run.returncode,0)
                self.assertFalse(json.loads(output.read_text())['complete'])
            finally:
                target.wait()

if __name__=='__main__': unittest.main()
