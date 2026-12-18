# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic offline controls, to be run exclusively in GitHub Actions."""
from pathlib import Path
import contextlib,io,json,subprocess as sp,sys,tempfile,time,unittest
from unittest.mock import patch
import sample
import analyze

def procstat(pid=41,start=99,comm='a (test) thread'):
    f=['S']+['0']*49
    for i,v in [(7,11),(9,2),(11,300),(12,60),(17,4),(19,start)]:f[i]=str(v)
    return f'{pid} ({comm}) '+' '.join(f)

class SamplerTests(unittest.TestCase):
    def test_real_stat_offsets_and_parentheses(self):
        s=sample.stat(procstat());self.assertEqual((s['minflt'],s['majflt'],s['utime'],s['stime'],s['threads'],s['starttime']),(11,2,300,60,4,99));self.assertEqual(s['comm'],'a (test) thread')
    def test_frames_not_spliced(self):
        a=sample.parse_frame('PROC 41\nSTAT '+procstat()+'\nFRAME_END\n');b=sample.parse_frame('PROC 42\nSTAT '+procstat(42)+'\nFRAME_END\n');self.assertEqual(len(a['processes']),1);self.assertEqual(b['processes'][0]['pid'],42)
    def test_missing_memory_is_unknown(self):
        p=sample.parse_frame('PROC 41\nSTAT '+procstat()+'\nERROR smaps_rollup:41\nFRAME_END\n');self.assertNotIn('memory_kib',p['processes'][0]);self.assertTrue(p['errors'])
    def test_partial_frame_is_not_success(self):self.assertFalse(sample.parse_frame('PROC 41\nSTAT '+procstat())['complete'])
    def test_tid_reuse_identity(self):self.assertNotEqual(sample.stat(procstat(start=1))['starttime'],sample.stat(procstat(start=2))['starttime'])
    def test_silent_process_has_hard_bound(self):
        at=time.monotonic();r=sample.bounded([sys.executable,'-c','import time;time.sleep(30)'],timeout=.15);self.assertTrue(r['timeout']);self.assertLess(time.monotonic()-at,2)
    def test_half_line_process_has_hard_bound(self):
        at=time.monotonic();r=sample.bounded([sys.executable,'-c',"import sys,time;sys.stdout.write('half');sys.stdout.flush();time.sleep(30)"],timeout=.15);self.assertTrue(r['timeout']);self.assertEqual(r['stdout'],'half');self.assertLess(time.monotonic()-at,2)
    def test_known_executable_scope(self):
        sample.validate('dev.idroid.panel','/data/user/0/dev.idroid.panel/files/dev/dirac/A/libikernel.so',2,1)
        for path in ['/data/user/0/other/files/dev/libikernel.so','/data/user/0/dev.idroid.panel/files/dev/../../libikernel.so']:
            with self.assertRaises(ValueError):sample.validate('dev.idroid.panel',path,2,1)
    def test_script_is_read_only(self):
        script=sample.script('/data/user/0/dev.idroid.panel/files/dev/A/libikernel.so',True)
        for banned in ['kill ','input ','am ','rm ','cp ','chmod ','su ','cmd ']:self.assertNotIn(banned,script)
        self.assertIn('ps -n -u $(id -u)',script)
    def test_failure_record_survives_timeout(self):
        with tempfile.TemporaryDirectory() as td:
            d=Path(td);m=d/'manifest.json';o=d/'failed.json';m.write_text(json.dumps(dict(base='b',qa='q',results={'A':{'kernel_sha256':'1234'}})))
            args=['--serial','fixture','--package','dev.idroid.panel','--variant','A','--manifest',str(m),'--executable','/data/user/0/dev.idroid.panel/files/dev/A/libikernel.so','--output',str(o),'--phase','idle','--duration','1']
            with patch.object(sample,'bounded',return_value=dict(stdout='',stderr='',returncode=None,timeout=True)),contextlib.redirect_stdout(io.StringIO()):self.assertEqual(sample.main(args),1)
            r=json.loads(o.read_bytes());self.assertFalse(r['complete']);self.assertIn('identity',r['error']);self.assertIn('identity_before',r)
    def test_interrupt_preserves_partial_frames(self):
        with tempfile.TemporaryDirectory() as td:
            d=Path(td);m=d/'manifest.json';o=d/'interrupt.json';m.write_text(json.dumps(dict(base='b',qa='q',results={'A':{'kernel_sha256':'1234'}})))
            args=['--serial','fixture','--package','dev.idroid.panel','--variant','A','--manifest',str(m),'--executable','/data/user/0/dev.idroid.panel/files/dev/A/libikernel.so','--output',str(o),'--phase','idle','--duration','1']
            calls=[dict(stdout='123\n1234  test\n',stderr='',returncode=0,timeout=False),KeyboardInterrupt()]
            with patch.object(sample,'bounded',side_effect=calls),contextlib.redirect_stdout(io.StringIO()):self.assertEqual(sample.main(args),1)
            r=json.loads(o.read_bytes());self.assertTrue(r['interrupted']);self.assertFalse(r['complete'])
    def test_missing_numbers_do_not_become_zero(self):
        f=dict(parsed=sample.parse_frame('PROC 41\nSTAT '+procstat()+'\nFRAME_END\n'))
        t=analyze.totals(f);self.assertNotIn('Pss_kib',t);self.assertEqual(t['threads'],4)
    def test_partial_frames_have_no_totals(self):
        self.assertIsNone(analyze.totals(dict(parsed=sample.parse_frame('PROC 41\nSTAT '+procstat()))))
    def test_reused_pid_is_not_a_cpu_delta(self):
        frames=[]
        for start in [1,2]:frames.append(dict(request_monotonic_ns=start,parsed=sample.parse_frame('PROC 41\nSTAT '+procstat(start=start)+'\nFRAME_END\n')))
        r=analyze.summarize(dict(variant='A',phase='idle',kernel='k',complete=True,frames=frames))
        self.assertEqual(r['survivor_deltas'][0]['matched_processes'],0);self.assertIsNone(r['Pss_kib']['median'])
if __name__=='__main__':unittest.main(verbosity=2)
