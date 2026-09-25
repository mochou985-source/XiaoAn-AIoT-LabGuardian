"""Persisted LAN safety supervision. Read-only polling; no actuator proxy.

Only a signed-in teacher can register literal RFC1918 device addresses or
acknowledge events. Acknowledgement is a work-log operation, never a reset.
"""
from __future__ import annotations
import asyncio
import ipaddress
import json
import math
import re
import time
from contextlib import closing
from urllib.parse import urlsplit
from urllib.request import Request, build_opener, HTTPRedirectHandler, ProxyHandler
from fastapi import APIRouter, Header, HTTPException, Query
from pydantic import BaseModel, Field

PRIVATE_NETS = tuple(ipaddress.ip_network(n) for n in ('10.0.0.0/8','172.16.0.0/12','192.168.0.0/16'))

def validate_node_url(value: str) -> str:
    try:
        p = urlsplit(value)
        ip = ipaddress.ip_address(p.hostname or '')
        if p.scheme != 'http' or p.username or p.password or p.query or p.fragment:
            raise ValueError()
        if p.path not in ('','/') or p.port not in (None,80) or not any(ip in n for n in PRIVATE_NETS):
            raise ValueError()
    except ValueError as exc:
        raise HTTPException(422,'P4 地址必须是 http://私有局域网IPv4，端口80，不接受主机名、路径或重定向') from exc
    return f'http://{ip}'

class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        raise ValueError('Device redirects are not accepted')

def fetch_status(base_url: str) -> dict:
    opener = build_opener(ProxyHandler({}), NoRedirect())
    request = Request(validate_node_url(base_url) + '/api/status', headers={'Accept':'application/json'})
    with opener.open(request, timeout=2) as response:
        raw = response.read(65537)
        if len(raw)>65536: raise ValueError('Device response is too large')
    result = json.loads(raw)
    if not isinstance(result,dict) or not isinstance(result.get('safety'),dict):
        raise ValueError('Device firmware has no safety status contract')
    return result

class NodeRequest(BaseModel):
    id: str = Field(min_length=1,max_length=64,pattern=r'^[A-Za-z0-9_-]+$')
    name: str = Field(min_length=1,max_length=96)
    base_url: str = Field(min_length=7,max_length=128)

class SafetyService:
    def __init__(self, db, require_teacher):
        self.db, self.require_teacher = db, require_teacher
        self.router = APIRouter(prefix='/api/v1/safety',tags=['safety'])
        self.task = None
        self.router.add_api_route('/overview',self.overview,methods=['GET'])
        self.router.add_api_route('/events',self.events,methods=['GET'])
        self.router.add_api_route('/nodes',self.register,methods=['POST'])
        self.router.add_api_route('/events/{event_id}/ack',self.ack,methods=['POST'])

    def init_db(self):
        with closing(self.db()) as c:
            c.executescript('''
            CREATE TABLE IF NOT EXISTS safety_nodes (
                id TEXT PRIMARY KEY, name TEXT NOT NULL, base_url TEXT NOT NULL,
                last_seen_at REAL, snapshot TEXT, last_error TEXT NOT NULL DEFAULT '',
                revision INTEGER NOT NULL DEFAULT 0);
            CREATE TABLE IF NOT EXISTS safety_events (
                id TEXT PRIMARY KEY, node_id TEXT NOT NULL, type TEXT NOT NULL,
                severity TEXT NOT NULL, title TEXT NOT NULL, detail TEXT NOT NULL,
                status TEXT NOT NULL, created_at REAL NOT NULL, updated_at REAL NOT NULL,
                acknowledged_at REAL, acknowledged_by TEXT,
                occurrence INTEGER NOT NULL DEFAULT 1);
            CREATE INDEX IF NOT EXISTS safety_event_node ON safety_events(node_id,created_at);
            ''')
            if 'revision' not in {row[1] for row in c.execute('PRAGMA table_info(safety_nodes)')}:
                c.execute('ALTER TABLE safety_nodes ADD COLUMN revision INTEGER NOT NULL DEFAULT 0')
            if 'occurrence' not in {row[1] for row in c.execute('PRAGMA table_info(safety_events)')}:
                c.execute('ALTER TABLE safety_events ADD COLUMN occurrence INTEGER NOT NULL DEFAULT 1')
            c.commit()

    async def start(self):
        self.init_db()
        self.task = asyncio.create_task(self.poll_loop())

    async def stop(self):
        if self.task:
            self.task.cancel()
            try: await self.task
            except asyncio.CancelledError: pass
            self.task = None

    def register(self, request: NodeRequest, authorization: str | None = Header(default=None)):
        self.require_teacher(authorization)
        url = validate_node_url(request.base_url)
        if not request.name.strip(): raise HTTPException(422,'节点名称不能为空')
        with closing(self.db()) as c:
            c.execute('BEGIN IMMEDIATE')
            count = c.execute('SELECT count(*) FROM safety_nodes').fetchone()[0]
            existing = c.execute('SELECT id FROM safety_nodes WHERE id=?',(request.id,)).fetchone()
            if count>=32 and not existing: raise HTTPException(409,'原型最多接入32个节点')
            c.execute('INSERT INTO safety_nodes(id,name,base_url) VALUES(?,?,?) '
                'ON CONFLICT(id) DO UPDATE SET name=excluded.name,base_url=excluded.base_url, '
                'last_seen_at=NULL,snapshot=NULL,last_error=\'\',revision=safety_nodes.revision+1',
                (request.id,request.name.strip(),url))
            c.commit()
        return {'node':{'id':request.id,'name':request.name,'base_url':url,'online':False},'polling':True}

    @staticmethod
    def finite(value):
        if not isinstance(value,(int,float)) or isinstance(value,bool): return None
        try: return value if math.isfinite(value) else None
        except OverflowError: return None

    @staticmethod
    def _integer(value, low=0, high=2**53-1):
        return isinstance(value,int) and not isinstance(value,bool) and low<=value<=high

    @classmethod
    def _normal_readings_valid(cls, payload):
        specs = {'temperature':(-40,125,False),'humidity':(0,100,False),
                 'smoke_raw':(0,4095,True),'co2_ppm':(0,65535,True),'tvoc_ppb':(0,65535,True)}
        for key,(low,high,integer) in specs.items():
            value=cls.finite(payload.get(key))
            if value is None or not low<=value<=high or (integer and int(value)!=value): return False
        return True

    @classmethod
    def _validate_payload(cls, node_id, payload):
        if not isinstance(payload,dict): raise ValueError('Invalid snapshot')
        safety,node=payload.get('safety'),payload.get('node')
        if not isinstance(safety,dict) or not isinstance(node,dict) or node.get('id') != node_id:
            raise ValueError('Node identity or safety contract mismatch')
        boot=payload.get('boot_id')
        if not isinstance(boot,str) or not re.fullmatch(r'[A-Za-z0-9_-]{1,64}',boot):
            raise ValueError('Invalid boot identity')
        status,quality=safety.get('status'),safety.get('sensor_quality')
        if status not in ('unknown','normal','warning','danger') or quality not in ('missing','stale','partial','valid'):
            raise ValueError('Invalid safety state')
        age,ttl=safety.get('sensor_age_ms'),safety.get('sensor_ttl_ms')
        if not cls._integer(ttl,100,60000) or (age is not None and not cls._integer(age)):
            raise ValueError('Invalid sensor freshness')
        if quality=='valid' and (age is None or age>ttl or not cls._normal_readings_valid(payload)):
            raise ValueError('Valid quality requires complete, finite, fresh readings')
        if status=='normal' and quality!='valid':
            raise ValueError('Missing, stale or partial evidence cannot be normal')
        for key in ('temperature','humidity','smoke_raw','co2_ppm','tvoc_ppb'):
            if payload.get(key) is not None and cls.finite(payload[key]) is None:
                raise ValueError('Invalid sensor numeric value')
        active = safety.get('active_events')
        if not isinstance(active,list) or len(active)>16: raise ValueError('Invalid event list')
        if status=='normal' and active: raise ValueError('Active events cannot describe normal safety')
        incoming = []
        ids=set()
        for e in active:
            if not isinstance(e,dict) or not isinstance(e.get('id'),str) or not re.fullmatch(r'[A-Za-z0-9_.-]{1,96}',e['id']):
                raise ValueError('Invalid event identity')
            if not e['id'].startswith(boot+'-') or e['id'] in ids: raise ValueError('Unrelated or duplicate event identity')
            ids.add(e['id'])
            if e.get('severity') not in ('warning','danger'): raise ValueError('Invalid event severity')
            for key,minimum,maximum in (('type',1,64),('title',1,160),('detail',0,800)):
                if (not isinstance(e.get(key),str) or not minimum<=len(e[key])<=maximum or
                    (minimum and not e[key].strip())):
                    raise ValueError('Invalid event text field')
            for key in ('acknowledged','recovery_ready'):
                if key in e and not isinstance(e[key],bool): raise ValueError('Invalid event boolean field')
            if 'created_uptime_ms' in e and not cls._integer(e['created_uptime_ms']): raise ValueError('Invalid event timestamp')
            if set(e)-{'id','type','severity','title','detail','acknowledged','recovery_ready','created_uptime_ms'}:
                raise ValueError('Unsupported event field')
            incoming.append((f"{node_id}:{e['id']}",e))
        encoded=json.dumps(payload,ensure_ascii=False,allow_nan=False)
        if len(encoded.encode('utf-8'))>65536: raise ValueError('Snapshot too large')
        return safety,incoming,encoded

    def ingest(self, node_id: str, payload: dict, now: float | None = None,
               *, expected_url: str | None = None, expected_revision: int | None = None):
        now = time.time() if now is None else now
        safety,incoming,encoded=self._validate_payload(node_id,payload)
        with closing(self.db()) as c:
            # Bind the result to the registration that started this request.
            # BEGIN IMMEDIATE also serializes recovery versus acknowledgement.
            c.execute('BEGIN IMMEDIATE')
            previous_row=c.execute('SELECT snapshot,base_url,revision FROM safety_nodes WHERE id=?',(node_id,)).fetchone()
            if not previous_row: raise ValueError('Node is not registered')
            if ((expected_url is not None and previous_row['base_url']!=expected_url) or
                (expected_revision is not None and previous_row['revision']!=expected_revision)):
                return False
            for event_id,e in incoming:
                c.execute('INSERT INTO safety_events(id,node_id,type,severity,title,detail,status,created_at,updated_at) '
                    'VALUES(?,?,?,?,?,?,\'active\',?,?) ON CONFLICT(id) DO UPDATE SET '
                    'updated_at=excluded.updated_at,detail=excluded.detail,severity=excluded.severity, '
                    'title=excluded.title,type=excluded.type, '
                    'status=CASE WHEN safety_events.status=\'recovered\' THEN \'active\' ELSE safety_events.status END, '
                    'occurrence=safety_events.occurrence+CASE WHEN safety_events.status=\'recovered\' THEN 1 ELSE 0 END, '
                    'acknowledged_at=CASE WHEN safety_events.status=\'recovered\' THEN NULL ELSE safety_events.acknowledged_at END, '
                    'acknowledged_by=CASE WHEN safety_events.status=\'recovered\' THEN NULL ELSE safety_events.acknowledged_by END',
                    (event_id,node_id,e['type'],e['severity'],e['title'],e['detail'],now,now))
            # Missing/stale/partial data and reboot are never accepted as proof
            # of recovery. Close only same-boot events after explicit local reset.
            previous = json.loads(previous_row['snapshot']) if previous_row and previous_row['snapshot'] else {}
            same_boot = payload.get('boot_id') and payload.get('boot_id') == previous.get('boot_id')
            if same_boot and safety.get('sensor_quality')=='valid' and safety.get('status')=='normal':
                ids = {item[0] for item in incoming}
                for row in c.execute('SELECT id FROM safety_events WHERE node_id=? AND status!=\'recovered\'',(node_id,)).fetchall():
                    local_id = row['id'][len(node_id)+1:]
                    if row['id'] not in ids and local_id.startswith(str(payload['boot_id'])+'-'):
                        c.execute('UPDATE safety_events SET status=\'recovered\',updated_at=? WHERE id=?',(now,row['id']))
            c.execute('UPDATE safety_nodes SET snapshot=?,last_seen_at=?,last_error=\'\' WHERE id=?',
                (encoded,now,node_id))
            c.commit()
        return True

    def poll_one(self,node):
        try: self.ingest(node['id'],fetch_status(node['base_url']),
                         expected_url=node['base_url'],expected_revision=node['revision'])
        except Exception:
            with closing(self.db()) as c:
                # Do not leak addresses, response contents or credentials.
                c.execute('UPDATE safety_nodes SET last_error=? WHERE id=? AND base_url=? AND revision=?',
                    ('节点暂时无法读取；保留原告警，不能判定安全',node['id'],node['base_url'],node['revision']))
                c.commit()

    async def poll_loop(self):
        while True:
            with closing(self.db()) as c: nodes=c.execute('SELECT * FROM safety_nodes').fetchall()
            for offset in range(0,len(nodes),4):
                await asyncio.gather(*(asyncio.to_thread(self.poll_one,n) for n in nodes[offset:offset+4]))
            await asyncio.sleep(2)

    def events(self,node_id: str = Query(default='',max_length=64),limit: int = Query(default=100,ge=1,le=500)):
        with closing(self.db()) as c:
            rows=c.execute('SELECT * FROM safety_events WHERE (?=\'\' OR node_id=?) ORDER BY '
                'CASE WHEN status=\'recovered\' THEN 1 ELSE 0 END,created_at DESC LIMIT ?', (node_id,node_id,limit)).fetchall()
        return {'events':[dict(row) for row in rows]}

    def overview(self):
        now=time.time()
        with closing(self.db()) as c:
            # One read transaction prevents mixing event and node snapshots.
            c.execute('BEGIN')
            events=[dict(row) for row in c.execute('SELECT * FROM safety_events ORDER BY '
                'CASE WHEN status=\'recovered\' THEN 1 ELSE 0 END,created_at DESC LIMIT 500')]
            rows=c.execute('SELECT * FROM safety_nodes ORDER BY name').fetchall()
            pending={row['node_id']:dict(row) for row in c.execute(
                'SELECT node_id,count(*) AS count,max(severity=\'danger\') AS danger '
                'FROM safety_events WHERE status!=\'recovered\' GROUP BY node_id')}
            per_node={row['id']:[dict(e) for e in c.execute(
                'SELECT * FROM safety_events WHERE node_id=? AND status!=\'recovered\' '
                'ORDER BY created_at DESC LIMIT 100',(row['id'],))] for row in rows}
        nodes=[]
        for row in rows:
            snap=json.loads(row['snapshot']) if row['snapshot'] else {}
            s=snap.get('safety',{})
            age=max(0,int((now-row['last_seen_at'])*1000)) if row['last_seen_at'] else None
            online=age is not None and age<=8000 and not row['last_error']
            quality=s.get('sensor_quality','missing') if online else 'stale' if snap else 'missing'
            active=per_node[row['id']]
            pending_node=pending.get(row['id'],{'count':0,'danger':0})
            status=s.get('status','unknown') if online else 'unknown'
            if quality in ('valid','partial'):
                sample_age,ttl=s.get('sensor_age_ms'),s.get('sensor_ttl_ms')
                if (not self._integer(sample_age) or not self._integer(ttl,100,60000) or
                    age is None or sample_age+age>ttl): quality='stale'
            if status=='normal' and (quality!='valid' or not self._normal_readings_valid(snap)):
                status='unknown'
            if pending_node['danger']: status='danger'
            elif pending_node['count'] and status not in ('danger','warning'): status='warning'
            if status not in ('normal','warning','danger'): status='unknown'
            node={'id':row['id'],'name':row['name'],'online':bool(online),'last_seen_at':row['last_seen_at'],
                'age_ms':age,'status':status,'sensor_quality':quality,'active_events':active,'error':row['last_error'],
                'pending_events':pending_node['count'],'active_events_truncated':pending_node['count']>len(active),
                'limits_configured':False,'vision':snap.get('vision',{}) if online else {'ready':False,'status':'unknown','age_ms':None}}
            for key in ('temperature','humidity','smoke_raw','co2_ppm','tvoc_ppb'):
                node[key]=self.finite(snap.get(key)) if online and quality in ('valid','partial') else None
            nodes.append(node)
        return {'nodes':nodes,'events':events,'server_time':now,'capabilities':{'ack':True,'remote_actuation':False}}

    def ack(self,event_id: str,authorization: str | None = Header(default=None)):
        actor=self.require_teacher(authorization)
        with closing(self.db()) as c:
            row=c.execute('SELECT * FROM safety_events WHERE id=?',(event_id,)).fetchone()
            if not row: raise HTTPException(404,'事件不存在')
            if row['status']=='active':
                now=time.time()
                c.execute('UPDATE safety_events SET status=\'acknowledged\',acknowledged_at=?,acknowledged_by=?,updated_at=? '
                    'WHERE id=? AND status=\'active\' AND occurrence=?',
                    (now,str(actor['name']),now,event_id,row['occurrence']))
                c.commit()
            result=c.execute('SELECT * FROM safety_events WHERE id=?',(event_id,)).fetchone()
        return {'event':dict(result),'device_reset':False}
