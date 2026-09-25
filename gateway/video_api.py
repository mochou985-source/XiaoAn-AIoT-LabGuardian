"""Optional bounded JPEG ingest/MJPEG relay. No URL proxy, disk video, or actuator API."""
from __future__ import annotations
import asyncio
from contextlib import contextmanager
from dataclasses import dataclass
import hashlib
import hmac
import json
from pathlib import Path
import re
import secrets
import sqlite3
import threading
import time
from typing import Callable
from fastapi import APIRouter, Header, HTTPException, Request
from fastapi.responses import JSONResponse, StreamingResponse
from pydantic import BaseModel, Field
from starlette.background import BackgroundTask

MAX_BYTES=192*1024
TTL_MS=3000
MAX_SOURCES=8
MAX_VIEWERS_PER_SOURCE=4
MAX_VIEWERS=16
TOKEN=re.compile(r'^[A-Za-z0-9_.-]{1,48}$')
SOURCE_ID=re.compile(r'^[a-f0-9]{24}$')

def jpeg_dimensions(data: bytes) -> tuple[int,int]:
    """Bounded baseline JPEG structural validation; no unbounded image decoder."""
    if not 16<=len(data)<=MAX_BYTES or data[:2]!=b'\xff\xd8' or data[-2:]!=b'\xff\xd9':
        raise HTTPException(422,'Invalid JPEG markers/size')
    pos=2;width=height=components=0;tables=set()
    while pos+3<len(data):
        if data[pos]!=255:break
        while pos<len(data) and data[pos]==255:pos+=1
        if pos+2>=len(data):break
        marker=data[pos];pos+=1
        if marker in (0,1,0xd8,0xd9) or 0xd0<=marker<=0xd7:break
        size=int.from_bytes(data[pos:pos+2],'big')
        if size<2 or pos+size>len(data):break
        if marker in (0xdb,0xc4):tables.add(marker)
        if marker==0xc0:
            if width or size<11 or data[pos+2]!=8:break
            height=int.from_bytes(data[pos+3:pos+5],'big')
            width=int.from_bytes(data[pos+5:pos+7],'big');components=data[pos+7]
            if not 1<=width<=640 or not 1<=height<=480 or components not in (1,3) or size!=8+3*components:break
        elif 0xc1<=marker<=0xcf and marker not in (0xc4,0xc8,0xcc):break
        elif marker==0xda:
            if not width or tables!={0xdb,0xc4} or size!=6+2*components or data[pos+2]!=components:break
            if data[pos+size-3:pos+size]!=b'\x00\x3f\x00':break
            scan=pos+size
            while scan<len(data)-1:
                if data[scan]!=255:scan+=1;continue
                scan+=1
                while scan<len(data) and data[scan]==255:scan+=1
                if scan>=len(data):break
                code=data[scan];scan+=1
                if code==0 or 0xd0<=code<=0xd7:continue
                if code==0xd9 and scan==len(data):return width,height
                break
            break
        pos+=size
    raise HTTPException(422,'Only bounded baseline JPEG is supported')

@dataclass(frozen=True)
class Frame:
    jpeg: bytes
    boot: str
    seq: int
    frame_id: str
    captured: float
    width: int
    height: int

class VideoStore:
    def __init__(self,db_path,clock=time.monotonic):
        self.db_path=Path(db_path);self.clock=clock
        self.lock=threading.RLock();self.frames={};self.viewers={};self.timers={}
        with self._db() as db:
            db.execute('''CREATE TABLE IF NOT EXISTS video_sources (
                id TEXT PRIMARY KEY,name TEXT NOT NULL,upload_hash TEXT NOT NULL,
                created_at INTEGER NOT NULL,last_boot TEXT NOT NULL DEFAULT '',
                last_seq INTEGER NOT NULL DEFAULT -1,retired_boots TEXT NOT NULL DEFAULT '[]')''')

    @contextmanager
    def _db(self):
        db=sqlite3.connect(self.db_path,timeout=2);db.row_factory=sqlite3.Row
        try:
            with db:yield db
        finally:db.close()

    def _drop_expired(self):
        now=self.clock()
        for identity,item in list(self.frames.items()):
            if (now-item.captured)*1000>=TTL_MS:self.frames.pop(identity,None)

    def register(self,name):
        with self.lock,self._db() as db:
            db.execute('BEGIN IMMEDIATE')
            if db.execute('SELECT count(*) FROM video_sources').fetchone()[0]>=MAX_SOURCES:
                raise HTTPException(409,'At most 8 video sources')
            identity=secrets.token_hex(12);key=secrets.token_urlsafe(32)
            db.execute('INSERT INTO video_sources(id,name,upload_hash,created_at) VALUES(?,?,?,?)',
                       (identity,name,hashlib.sha256(key.encode()).hexdigest(),int(time.time())))
            return {'id':identity,'name':name,'upload_key':key,
                    'upload_path':f'/api/v1/video/sources/{identity}/frame',
                    'stream_path':f'/api/v1/video/sources/{identity}/stream.mjpg'}

    def authorize(self,identity,key):
        if not SOURCE_ID.fullmatch(identity):raise HTTPException(404,'Unknown video source')
        with self.lock,self._db() as db:
            row=db.execute('SELECT * FROM video_sources WHERE id=?',(identity,)).fetchone()
        if not row or not key or len(key)>128 or not hmac.compare_digest(
                row['upload_hash'],hashlib.sha256(key.encode()).hexdigest()):
            raise HTTPException(401,'Invalid video upload credential')
        return row

    def accept(self,identity,key,jpeg,boot,seq,frame_id,age_ms):
        width,height=jpeg_dimensions(jpeg)
        if age_ms<0 or age_ms>=TTL_MS:raise HTTPException(409,'Frame already expired')
        with self.lock,self._db() as db:
            self._drop_expired()
            row=self.authorize(identity,key)
            retired=json.loads(row['retired_boots'])
            if row['last_boot']==boot:
                if seq<=row['last_seq']:raise HTTPException(409,'Duplicate or old frame sequence')
            elif row['last_boot']:
                if boot in retired:raise HTTPException(409,'Retired boot cannot resume')
                if identity in self.frames:raise HTTPException(409,'Current boot still has a fresh frame')
                if len(retired)>=64:raise HTTPException(409,'Boot history full; register a new source')
                retired.append(row['last_boot'])
            db.execute('UPDATE video_sources SET last_boot=?,last_seq=?,retired_boots=? WHERE id=?',
                       (boot,seq,json.dumps(retired),identity))
            self.frames[identity]=Frame(bytes(jpeg),boot,seq,frame_id,self.clock()-age_ms/1000,width,height)
            prior=self.timers.pop(identity,None)
            if prior:prior.cancel()
            try:
                self.timers[identity]=asyncio.get_running_loop().call_later(
                    (TTL_MS-age_ms)/1000,self.expire,identity,boot,seq)
            except RuntimeError:pass  # Unit-test store calls have no event loop.
            return {'accepted':True,'seq':seq,'frame_id':frame_id,'ttl_ms':TTL_MS,'age_ms':age_ms}

    def expire(self,identity,boot,seq):
        with self.lock:
            item=self.frames.get(identity)
            if item and (item.boot,item.seq)==(boot,seq):self.frames.pop(identity,None)
            self.timers.pop(identity,None)

    def frame(self,identity):
        with self.lock:
            self._drop_expired();return self.frames.get(identity)

    def sources(self):
        with self.lock,self._db() as db:
            self._drop_expired()
            result=[]
            for row in db.execute('SELECT id,name FROM video_sources ORDER BY created_at,id'):
                item=self.frames.get(row['id'])
                result.append({'id':row['id'],'name':row['name'],'available':item is not None,
                    'age_ms':int((self.clock()-item.captured)*1000) if item else None,
                    'seq':item.seq if item else None,'frame_id':item.frame_id if item else None,
                    'viewers':self.viewers.get(row['id'],0),'ttl_ms':TTL_MS,
                    'stream_path':f"/api/v1/video/sources/{row['id']}/stream.mjpg"})
            return {'sources':result}

    def delete(self,identity):
        with self.lock,self._db() as db:
            changed=db.execute('DELETE FROM video_sources WHERE id=?',(identity,)).rowcount
            self.frames.pop(identity,None)
            timer=self.timers.pop(identity,None)
            if timer:timer.cancel()
            if not changed:raise HTTPException(404,'Unknown video source')

    def acquire(self,identity):
        with self.lock:
            if self.frame(identity) is None:raise HTTPException(503,'No fresh video frame')
            if self.viewers.get(identity,0)>=MAX_VIEWERS_PER_SOURCE or sum(self.viewers.values())>=MAX_VIEWERS:
                raise HTTPException(429,'Video viewer limit reached')
            self.viewers[identity]=self.viewers.get(identity,0)+1
        return ViewerLease(self,identity)

class ViewerLease:
    def __init__(self,store,identity):self.store=store;self.identity=identity;self.closed=False
    def close(self):
        with self.store.lock:
            if self.closed:return
            self.closed=True
            remaining=self.store.viewers.get(self.identity,1)-1
            if remaining:self.store.viewers[self.identity]=remaining
            else:self.store.viewers.pop(self.identity,None)

async def stream_frames(store,identity,request,lease):
    previous=None
    try:
        while not await request.is_disconnected():
            item=store.frame(identity)
            if item is None:break
            token=(item.boot,item.seq)
            if token!=previous:
                previous=token
                yield (b'--frame\r\nContent-Type: image/jpeg\r\nContent-Length: '+
                       str(len(item.jpeg)).encode()+b'\r\nX-Frame-Seq: '+str(item.seq).encode()+
                       b'\r\n\r\n'+item.jpeg+b'\r\n')
            await asyncio.sleep(.05)
    finally:lease.close()

class SourceRequest(BaseModel):
    name: str=Field(min_length=1,max_length=80)

def _integer(request,name,max_value):
    value=request.headers.get(name,'')
    if not value or len(value)>10 or not value.isascii() or not value.isdecimal() or int(value)>max_value:
        raise HTTPException(422,'Invalid video frame metadata')
    return int(value)

def create_video_router(require_teacher: Callable,db_path):
    store=VideoStore(db_path)
    router=APIRouter(prefix='/api/v1/video',tags=['video'])
    router.video_store=store

    @router.post('/sources')
    def register(body: SourceRequest,authorization: str|None=Header(default=None)):
        require_teacher(authorization)
        return JSONResponse(store.register(body.name),headers={'Cache-Control':'no-store'})

    @router.get('/sources')
    def sources():return store.sources()

    @router.get('/sources/{identity}/status.json')
    def source_status(identity: str):
        row = next((s for s in store.sources()['sources'] if s['id']==identity), None)
        if row is None: raise HTTPException(404,'Unknown video source')
        return {'stream_ready':row['available'], 'frame_age_ms':row['age_ms'],
                'frame_seq':row['seq'] or 0, 'frame_id':row['frame_id'] or ''}

    @router.delete('/sources/{identity}')
    def delete(identity: str,authorization: str|None=Header(default=None)):
        require_teacher(authorization);store.delete(identity);return {'deleted':True}

    @router.post('/sources/{identity}/frame')
    async def upload(identity: str,request: Request):
        started=store.clock()
        key=request.headers.get('x-upload-key','')
        store.authorize(identity,key)
        if request.headers.get('content-type','').split(';')[0].lower()!='image/jpeg':
            raise HTTPException(415,'Expected image/jpeg')
        seq=_integer(request,'x-frame-seq',0xffffffff)
        age=_integer(request,'x-frame-age-ms',TTL_MS)
        boot=request.headers.get('x-frame-boot','');frame_id=request.headers.get('x-frame-id','')
        if not seq or not TOKEN.fullmatch(boot) or not TOKEN.fullmatch(frame_id):
            raise HTTPException(422,'Invalid video frame identity')
        length=request.headers.get('content-length')
        if length and (not length.isdecimal() or int(length)>MAX_BYTES):raise HTTPException(413,'Frame too large')
        body=bytearray()
        try:
            async with asyncio.timeout(2.0):
                async for part in request.stream():
                    if len(body)+len(part)>MAX_BYTES:raise HTTPException(413,'Frame too large')
                    body.extend(part)
        except TimeoutError:raise HTTPException(408,'Frame upload timed out')
        age+=int((store.clock()-started)*1000)
        return store.accept(identity,key,bytes(body),boot,seq,frame_id,age)

    @router.get('/sources/{identity}/stream.mjpg')
    async def stream(identity: str,request: Request):
        if not SOURCE_ID.fullmatch(identity):raise HTTPException(404,'Unknown video source')
        lease=store.acquire(identity)
        return StreamingResponse(stream_frames(store,identity,request,lease),
            media_type='multipart/x-mixed-replace; boundary=frame',
            headers={'Cache-Control':'no-store','X-Accel-Buffering':'no'},
            background=BackgroundTask(lease.close))

    return router
