import os, sys, unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'gateway'))
from vision_api import VisionService, parse_result, analyze

SOURCE='a'*24
RESULT={'outcome':'attention','summary':'可见烟雾','action':'请现场核查'}
class VisionTests(unittest.TestCase):
    def setUp(self):
        self.now=100.0;self.sent=[]
        self.frame=SimpleNamespace(captured=99.0,jpeg=b'fixture',boot='boot1',seq=1,frame_id='boot1.1')
        self.latest=self.frame
        self.store=SimpleNamespace(frame=lambda source:self.latest)
        self.env=patch.dict(os.environ,ARK_API_KEY='test-only',LABGUARDIAN_P4_NOTICE_KEY='x'*40);self.env.start()
        self.addCleanup(self.env.stop)
        self.svc=VisionService(self.store,{'enabled':True,'model':'test','sources':{SOURCE:{'p4_url':'http://192.168.1.25'}}},
            analyzer=lambda *args:dict(RESULT),poster=self.post,clock=lambda:self.now)
    def post(self,*args):self.sent.append(args);return {'accepted':True}
    def test_fresh_attention_delivered_without_actuator_command(self):
        self.svc.process(SOURCE,self.frame)
        self.assertEqual(len(self.sent),1)
        self.assertTrue(self.sent[0][0].endswith('/api/vision/notice'))
        self.assertEqual(set(self.sent[0][1]),{'outcome','summary','action','notice_id','frame_id','age_ms'})
        self.assertEqual(self.svc.status()['sources'][0]['delivery'],'accepted_by_p4')
    def test_bad_output_not_delivered(self):
        self.svc.analyzer=lambda *args:{'outcome':'safe','summary':'ok','action':'ok'}
        self.svc.process(SOURCE,self.frame)
        self.assertFalse(self.sent);self.assertFalse(self.svc.status()['sources'][0]['available'])
    def test_expired_before_analysis(self):
        self.now=104;self.svc.process(SOURCE,self.frame);self.assertFalse(self.sent)
    def test_slow_analysis_rejected(self):
        def slow(*args):self.now=135;return RESULT
        self.svc.analyzer=slow;self.svc.process(SOURCE,self.frame);self.assertFalse(self.sent)
    def test_reboot_or_disconnect_rejected(self):
        for value in [None,SimpleNamespace(boot='boot2')]:
            self.latest=value;self.svc.process(SOURCE,self.frame)
        self.assertFalse(self.sent)
    def test_busy_is_not_playback_confirmation(self):
        self.svc.poster=lambda *args:{'accepted':False}
        self.svc.process(SOURCE,self.frame)
        self.assertEqual(self.svc.status()['sources'][0]['delivery'],'not_confirmed')
    def test_shutdown_blocks_late_dispatch(self):
        self.svc.stopping=True;self.svc.process(SOURCE,self.frame);self.assertFalse(self.sent)
    def test_status_expires(self):
        self.svc.process(SOURCE,self.frame);self.now=131
        self.assertFalse(self.svc.status()['sources'][0]['available'])
    def test_model_output_bounds(self):
        import json
        for bad in [{**RESULT,'summary':'x'*41},{**RESULT,'action':'\n'},[],None]:
            with self.assertRaises((ValueError,TypeError)):parse_result(json.dumps(bad))
    def test_truncated_model_response_rejected(self):
        with patch('vision_api.post_json',return_value={'choices':[{'finish_reason':'length','message':{'content':'{}'}}]}):
            with self.assertRaises(ValueError):analyze(b'fixture','test','test')

if __name__=='__main__':unittest.main()
