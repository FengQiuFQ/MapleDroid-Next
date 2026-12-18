# SPDX-License-Identifier: GPL-3.0-or-later
import copy,hashlib,unittest
import measure
LINE='qa.wordspan schema=1 pid=2 tid=3 hit=1 words=3 guest_pages=2 host_page=4096 full_bytes=32768 span_bytes=20 full_host_pages=8 span_host_pages=2 geometry_ok=1 begin_ns=10 end_ns=30 cpu_ns=10 wall_ns=20 minflt=1 majflt=0\n'
class Check(unittest.TestCase):
 def setUp(self):
  self.m={'base':measure.BASE,'qa':'q','same_observation':True,'probe':'IDROID_QA_WORDSPAN=1','results':{'A':{'kernel':'k'},'B':{'kernel':'b'}}}
  self.r={'base':measure.BASE,'qa':'q','variant':'A','kernel_sha256':'k','log_sha256':hashlib.sha256(LINE.encode()).hexdigest(),'probe_enabled':True,'complete':True,'verified_executable':{'path':'/data/user/0/dev.idroid.panel/files/dev/test/A/libikernel.so','sha256':'k'},'thermal_before':1,'thermal_after':1,'host_page_size':4096,'trial':'a1','workload':'home-boot'}
 def check(self,line=LINE):
  self.r['log_sha256']=hashlib.sha256(line.encode()).hexdigest();return measure.validate(self.m,self.r,line.encode())
 def test_valid(self):self.assertEqual(self.check()['state'],'hit_measured')
 def test_no_log_is_unknown(self):self.assertEqual(self.check('')['state'],'coverage_unknown')
 def test_unknown_time(self):
  s=LINE.replace('cpu_ns=10','cpu_ns=-1');self.assertEqual(self.check(s)['state'],'hit_timing_unknown');self.assertEqual(self.check(s)['timing_rows'],0);self.assertIsNone(self.check(s)['cpu_ns']['median'])
 def test_wrong_binary(self):
  self.r['kernel_sha256']='wrong'
  with self.assertRaises(ValueError):self.check()
 def test_incomplete(self):
  self.r['complete']=False
  with self.assertRaises(ValueError):self.check()
 def test_bad_count(self):
  with self.assertRaises(ValueError):self.check(LINE.replace('span_bytes=20','span_bytes=40000'))
 def test_raw_content(self):
  with self.assertRaises(ValueError):self.check(LINE+'random content\n')
 def test_duplicate(self):
  with self.assertRaises(ValueError):self.check(LINE+LINE)
 def test_scope(self):
  self.r['verified_executable']['path']='/data/user/0/other/files/dev/test/libikernel.so'
  with self.assertRaises(ValueError):self.check()
 def test_hash(self):
  self.r['log_sha256']='wrong'
  with self.assertRaises(ValueError):measure.validate(self.m,self.r,LINE.encode())
 def test_thermal(self):
  self.r['thermal_after']=2;self.assertFalse(self.check()['thermal_matched'])
 def test_partial(self):
  with self.assertRaises(ValueError):self.check(LINE.split(' wall_ns')[0])
 def test_host_page(self):
  self.r['host_page_size']=16384
  with self.assertRaises(ValueError):self.check()
 def test_bad_host_page(self):
  self.r['host_page_size']=0
  with self.assertRaises(ValueError):self.check()
 def test_probe_mismatch(self):
  self.m['same_observation']=False
  with self.assertRaises(ValueError):self.check()
 def test_interval(self):
  with self.assertRaises(ValueError):self.check(LINE.replace('wall_ns=20','wall_ns=30'))
if __name__=='__main__':unittest.main(verbosity=2)
