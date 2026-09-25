from pathlib import Path
import sys
import threading
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools/maixcam_pro'))
from wifi_uplink import WifiUplink

class UplinkTest(unittest.TestCase):
    def test_disabled_and_configuration_validation(self):
        disabled=WifiUplink()
        self.assertFalse(disabled.stats()['enabled']);self.assertIsNone(disabled._thread)
        disabled.close()
        base={'enabled':True,'gateway_url':'http://127.0.0.1:8000','source_id':'a'*24,'upload_key':'test-key-'*5}
        for changed in ({'gateway_url':'http://127.0.0.1/other'}, {'source_id':'../escape'}, {'upload_key':''}):
            with self.assertRaises(ValueError):WifiUplink(dict(base,**changed))
    def test_one_worker_drops_intermediate_frame_no_redirect(self):
        entered=threading.Event();release=threading.Event();sent=[]
        class Client:
            trust_env=True
            def post(self,url,**kw):
                sent.append(kw)
                if len(sent)==1:entered.set();release.wait(1)
                return SimpleNamespace(status_code=200,close=lambda:None)
            def close(self):pass
        with patch('wifi_uplink._make_client',return_value=Client()):
            uplink=WifiUplink({'enabled':True,'gateway_url':'http://127.0.0.1:8000',
                               'source_id':'a'*24,'upload_key':'test-key-'*5})
            fixture=b'\xff\xd8'+b'test-only-bytes'+b'\xff\xd9'
            try:
                self.assertTrue(uplink.submit(fixture,'f.1',1,time.monotonic(),'boot'))
                self.assertTrue(entered.wait(.5))
                uplink.submit(fixture,'f.2',2,time.monotonic(),'boot')
                uplink.submit(fixture,'f.3',3,time.monotonic(),'boot')
                release.set()
                deadline=time.monotonic()+1.5
                while len(sent)<2 and time.monotonic()<deadline:time.sleep(.02)
                self.assertEqual([x['headers']['X-Frame-Seq'] for x in sent],['1','3'])
                self.assertFalse(sent[0]['allow_redirects'])
                self.assertGreaterEqual(uplink.stats()['dropped'],1)
            finally:release.set();uplink.close()

if __name__=='__main__':unittest.main()
