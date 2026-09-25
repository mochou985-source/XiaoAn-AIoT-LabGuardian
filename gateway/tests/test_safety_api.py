"""Gateway safety regressions; all network and device traffic is simulated."""
import json
import sqlite3
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest.mock import patch

# Works both beside the review copy and in gateway/tests. Install gateway
# requirements before running, or add an isolated dependency directory to sys.path.
HERE=Path(__file__).resolve().parent
sys.path.insert(0,str(HERE if (HERE/'safety_api.py').exists() else HERE.parent))
from fastapi import FastAPI, HTTPException
from fastapi.testclient import TestClient
from safety_api import SafetyService, NodeRequest, validate_node_url


class SafetyTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        path=Path(self.temp.name)/'test.sqlite'
        class TestConnection(sqlite3.Connection):
            def __exit__(self,*args):
                try: return super().__exit__(*args)
                finally: self.close()
        def db():
            c=sqlite3.connect(path,factory=TestConnection); c.row_factory=sqlite3.Row; return c
        def teacher(auth):
            if auth!='Bearer test-teacher': raise HTTPException(403,'teacher required')
            return {'name':'测试教师'}
        self.db=db
        self.service=SafetyService(db,teacher)
        self.service.init_db()
        app=FastAPI(); app.include_router(self.service.router)
        self.client=TestClient(app)
        self.headers={'Authorization':'Bearer test-teacher'}
        self.register()

    def tearDown(self):
        self.client.close(); self.temp.cleanup()

    def register(self,url='http://192.168.8.11'):
        return self.service.register(NodeRequest(id='P4-1',name='实验台1',base_url=url),'Bearer test-teacher')

    def payload(self,status='danger',quality='valid',events=True,boot='B1'):
        return {'node':{'id':'P4-1'},'boot_id':boot,
            'temperature':60 if status=='danger' else 25,'humidity':50,
            'smoke_raw':100,'co2_ppm':500,'tvoc_ppb':20,
            'safety':{'status':status,'sensor_quality':quality,'sensor_age_ms':0,'sensor_ttl_ms':8000,
                'active_events':[{'id':boot+'-1','type':'temperature','severity':'danger',
                    'title':'温度超限','detail':'现场待核查','acknowledged':False,
                    'recovery_ready':False,'created_uptime_ms':1200}] if events else []}}

    def event(self):
        return self.service.events('',100)['events'][0]

    def node_row(self):
        with self.db() as c:
            return dict(c.execute('SELECT * FROM safety_nodes WHERE id=?',('P4-1',)).fetchone())

    def test_empty_and_auth(self):
        node=self.client.get('/api/v1/safety/overview').json()['nodes'][0]
        self.assertFalse(node['online']); self.assertIsNone(node['temperature'])
        self.assertEqual(node['status'],'unknown')
        self.assertEqual(self.client.post('/api/v1/safety/nodes',json={'id':'P4-2','name':'实验台2','base_url':'http://192.168.8.12'}).status_code,403)
        self.assertEqual(self.client.post('/api/v1/safety/events/missing/ack').status_code,403)

    def test_private_address_boundary(self):
        for url in ('http://127.0.0.1','http://169.254.169.254','http://example.com','http://192.168.1.2:8000',
                    'https://192.168.1.2','http://u:p@192.168.1.2','http://192.168.1.2/private','http://[::1]'):
            with self.assertRaises(HTTPException,msg=url): validate_node_url(url)
        self.assertEqual(validate_node_url('http://10.1.2.3/'),'http://10.1.2.3')

    def test_ack_does_not_resolve_and_duplicate_is_idempotent(self):
        self.service.ingest('P4-1',self.payload()); self.service.ingest('P4-1',self.payload())
        self.assertEqual(len(self.service.events('',100)['events']),1)
        event_id=self.event()['id']
        first=self.client.post(f'/api/v1/safety/events/{event_id}/ack',headers=self.headers).json()
        second=self.client.post(f'/api/v1/safety/events/{event_id}/ack',headers=self.headers).json()
        self.assertFalse(first['device_reset']); self.assertEqual(first['event']['status'],'acknowledged')
        self.assertEqual(first['event']['acknowledged_at'],second['event']['acknowledged_at'])
        self.service.ingest('P4-1',self.payload())
        self.assertEqual(self.event()['status'],'acknowledged')
        self.assertEqual(self.service.overview()['nodes'][0]['status'],'danger')

    def test_loss_partial_and_reboot_cannot_close(self):
        self.service.ingest('P4-1',self.payload(),time.time()-30)
        node=self.service.overview()['nodes'][0]
        self.assertFalse(node['online']); self.assertEqual(node['status'],'danger'); self.assertIsNone(node['temperature'])
        for quality in ('partial','stale','missing'):
            self.service.ingest('P4-1',self.payload('unknown',quality,False))
            self.assertEqual(self.event()['status'],'active')
        for _ in range(2):
            self.service.ingest('P4-1',self.payload('normal','valid',False,boot='B2'))
            self.assertEqual(self.event()['status'],'active')

    def test_same_boot_confirmed_recovery(self):
        self.service.ingest('P4-1',self.payload())
        self.service.ingest('P4-1',self.payload('normal','valid',False))
        self.assertEqual(self.event()['status'],'recovered')
        self.assertEqual(self.service.overview()['nodes'][0]['status'],'normal')

    def test_same_boot_warning_does_not_close_absent_event(self):
        self.service.ingest('P4-1',self.payload())
        self.service.ingest('P4-1',self.payload('warning','valid',False))
        self.assertEqual(self.event()['status'],'active')

    def test_explicit_event_list_required_before_recovery(self):
        self.service.ingest('P4-1',self.payload())
        for missing in (True,False):
            p=self.payload('normal','valid',False)
            if missing: del p['safety']['active_events']
            else: p['safety']['active_events']=None
            with self.assertRaises(ValueError): self.service.ingest('P4-1',p)
            self.assertEqual(self.event()['status'],'active')

    def test_normal_requires_valid_quality(self):
        for quality in ('missing','stale','partial'):
            with self.subTest(quality=quality), self.assertRaises(ValueError):
                self.service.ingest('P4-1',self.payload('normal',quality,False))

    def test_valid_quality_requires_complete_valid_readings(self):
        invalid={'temperature':(None,True,-41,126,float('inf'),float('nan')),
                 'humidity':(None,-1,101,'50'), 'smoke_raw':(None,-1,4096,1.5),
                 'co2_ppm':(None,-1,65536,True), 'tvoc_ppb':(None,-1,65536,1.1)}
        for key,values in invalid.items():
            for value in values:
                p=self.payload('normal','valid',False); p[key]=value
                with self.subTest(key=key,value=value), self.assertRaises(ValueError): self.service.ingest('P4-1',p)
            p=self.payload('normal','valid',False); del p[key]
            with self.subTest(missing=key), self.assertRaises(ValueError): self.service.ingest('P4-1',p)

    def test_sensor_freshness_contract(self):
        for key,values in {'sensor_age_ms':(None,-1,True,8001,'0'),
                           'sensor_ttl_ms':(None,True,0,99,60001,'8000')}.items():
            for value in values:
                p=self.payload('normal','valid',False); p['safety'][key]=value
                with self.subTest(key=key,value=value), self.assertRaises(ValueError): self.service.ingest('P4-1',p)

    def test_identity_and_event_types_are_rejected_atomically(self):
        changes={'id':(None,1,'B2-1','B1-'+'x'*97), 'severity':(None,'normal',False),
                 'type':(None,{},'', 'x'*65), 'title':(None,1,'',' '*3,'x'*161),
                 'detail':(None,[], 'x'*801), 'acknowledged':(0,'false',None),
                 'recovery_ready':(1,'true',None),'created_uptime_ms':(-1,True,1.2,2**54)}
        for key,values in changes.items():
            for value in values:
                p=self.payload(); p['safety']['active_events'][0][key]=value
                with self.subTest(key=key,value=value), self.assertRaises(ValueError): self.service.ingest('P4-1',p)
        p=self.payload(); p['safety']['active_events'][0]['unsupported']='x'
        with self.assertRaises(ValueError): self.service.ingest('P4-1',p)
        for invalid in ('P4-other',None,True):
            p=self.payload(); p['node']['id']=invalid
            with self.assertRaises(ValueError): self.service.ingest('P4-1',p)
        self.assertEqual(self.service.events('',100)['events'],[])

    def test_duplicate_and_oversized_event_lists_rejected(self):
        p=self.payload(); p['safety']['active_events']*=2
        with self.assertRaises(ValueError): self.service.ingest('P4-1',p)
        p=self.payload(); p['safety']['active_events']*=17
        with self.assertRaises(ValueError): self.service.ingest('P4-1',p)
        p=self.payload(); p['extra']='x'*65536
        with self.assertRaises(ValueError): self.service.ingest('P4-1',p)
        p=self.payload('normal')
        with self.assertRaises(ValueError): self.service.ingest('P4-1',p)

    def test_reappearance_reopens_event_and_clears_ack(self):
        self.service.ingest('P4-1',self.payload())
        self.service.ack(self.event()['id'],'Bearer test-teacher')
        self.service.ingest('P4-1',self.payload('normal','valid',False))
        self.service.ingest('P4-1',self.payload())
        e=self.event(); self.assertEqual(e['status'],'active'); self.assertEqual(e['occurrence'],2)
        self.assertIsNone(e['acknowledged_at']); self.assertIsNone(e['acknowledged_by'])

    def test_overview_expires_sample_before_http_connection(self):
        p=self.payload('normal','valid',False); p['safety']['sensor_age_ms']=7990
        self.service.ingest('P4-1',p,now=100)
        with patch('safety_api.time.time',return_value=100.02): node=self.service.overview()['nodes'][0]
        self.assertTrue(node['online']); self.assertEqual(node['status'],'unknown')
        self.assertEqual(node['sensor_quality'],'stale'); self.assertIsNone(node['temperature'])

    def test_stale_measurement_does_not_hide_latched_danger(self):
        p=self.payload(); p['safety']['sensor_age_ms']=7990
        self.service.ingest('P4-1',p,now=100)
        with patch('safety_api.time.time',return_value=100.02): node=self.service.overview()['nodes'][0]
        self.assertEqual(node['status'],'danger'); self.assertEqual(node['sensor_quality'],'stale')
        self.assertIsNone(node['temperature'])

    def test_overview_defends_old_invalid_normal_snapshots(self):
        for quality,remove_key in (('partial',None),('valid','tvoc_ppb')):
            p=self.payload('normal',quality,False)
            if remove_key: del p[remove_key]
            with self.db() as c: c.execute('UPDATE safety_nodes SET snapshot=?,last_seen_at=?', (json.dumps(p),time.time()))
            self.assertEqual(self.service.overview()['nodes'][0]['status'],'unknown')

    def test_poll_result_is_bound_to_registration_revision(self):
        for url in ('http://192.168.8.12','http://192.168.8.12'):
            old=self.node_row()
            def fetch(_):
                self.register(url); return self.payload()
            with patch('safety_api.fetch_status',side_effect=fetch): self.service.poll_one(old)
            new=self.node_row()
            self.assertGreater(new['revision'],old['revision'])
            self.assertIsNone(new['snapshot']); self.assertEqual(new['last_error'],'')
            self.assertEqual(self.service.events('',100)['events'],[])

    def test_old_poll_error_does_not_poison_new_registration(self):
        old=self.node_row()
        def fetch(_):
            self.register('http://192.168.8.12'); raise OSError('old address timed out')
        with patch('safety_api.fetch_status',side_effect=fetch): self.service.poll_one(old)
        self.assertEqual(self.node_row()['last_error'],'')

    def test_current_poll_error_retains_events_and_reports_unknown_connection(self):
        self.service.ingest('P4-1',self.payload()); old=self.node_row()
        with patch('safety_api.fetch_status',side_effect=OSError('timeout')): self.service.poll_one(old)
        node=self.service.overview()['nodes'][0]
        self.assertFalse(node['online']); self.assertEqual(node['status'],'danger')
        self.assertEqual(len(node['active_events']),1)

    def race_ack(self,reopen):
        self.service.ingest('P4-1',self.payload()); event_id=self.event()['id']
        original_db=self.db; fired=[]
        class Connection:
            def __init__(self): self.c=original_db()
            def execute(self,sql,args=()):
                if sql.startswith('UPDATE safety_events SET status=') and not fired:
                    fired.append(True)
                    with original_db() as other:
                        other.execute("UPDATE safety_events SET status='recovered' WHERE id=?",(event_id,))
                        if reopen:
                            other.execute("UPDATE safety_events SET status='active',occurrence=occurrence+1 WHERE id=?",(event_id,))
                return self.c.execute(sql,args)
            def commit(self): self.c.commit()
            def close(self): self.c.close()
        self.service.db=Connection
        try: result=self.service.ack(event_id,'Bearer test-teacher')['event']
        finally: self.service.db=original_db
        self.assertTrue(fired); self.assertIsNone(result['acknowledged_at'])
        self.assertEqual(result['status'],'active' if reopen else 'recovered')

    def test_ack_cannot_overwrite_concurrent_recovery(self): self.race_ack(False)
    def test_ack_cannot_acknowledge_concurrent_new_occurrence(self): self.race_ack(True)

    def test_pending_summary_ignores_display_limits(self):
        self.service.ingest('P4-1',self.payload(),now=1)
        with self.db() as c:
            for i in range(510):
                c.execute('INSERT INTO safety_events(id,node_id,type,severity,title,detail,status,created_at,updated_at) '
                    "VALUES(?,?,'test','warning','warning','','active',?,?)",(f'X:{i}','P4-1',i+2,i+2))
            p=self.payload('normal','valid',False)
            c.execute('UPDATE safety_nodes SET snapshot=?,last_seen_at=?',(json.dumps(p),time.time()))
        data=self.service.overview(); node=data['nodes'][0]
        self.assertEqual(len(data['events']),500); self.assertEqual(len(node['active_events']),100)
        self.assertEqual(node['pending_events'],511); self.assertTrue(node['active_events_truncated'])
        self.assertEqual(node['status'],'danger')

    def test_database_persistence_and_legacy_schema_migration(self):
        self.service.ingest('P4-1',self.payload())
        restarted=SafetyService(self.db,self.service.require_teacher); restarted.init_db()
        self.assertEqual(len(restarted.events('',100)['events']),1)
        with self.db() as c:
            c.execute('ALTER TABLE safety_nodes DROP COLUMN revision')
            c.execute('ALTER TABLE safety_events DROP COLUMN occurrence')
        restarted.init_db()
        self.assertEqual(restarted.events('',100)['events'][0]['occurrence'],1)
        self.assertEqual(self.node_row()['revision'],0)


if __name__=='__main__': unittest.main(verbosity=2)
