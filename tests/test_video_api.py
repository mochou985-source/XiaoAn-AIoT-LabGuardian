import asyncio
import base64
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import sys
import tempfile
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'gateway'))
from fastapi import FastAPI, HTTPException
from fastapi.testclient import TestClient
from video_api import VideoStore,create_video_router,jpeg_dimensions,stream_frames,MAX_BYTES

# Actual encoded JPEG test fixture; never substituted for a production frame.
JPEG=base64.b64decode('/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAoHBwgHBgoICAgLCgoLDhgQDg0NDh0VFhEYIx8lJCIfIiEmKzcvJik0KSEiMEExNDk7Pj4+JS5ESUM8SDc9Pjv/2wBDAQoLCw4NDhwQEBw7KCIoOzs7Ozs7Ozs7Ozs7Ozs7Ozs7Ozs7Ozs7Ozs7Ozs7Ozs7Ozs7Ozs7Ozs7Ozs7Ozs7Ozv/wAARCAAMABADASIAAhEBAxEB/8QAHwAAAQUBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM2JyggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZnaGlqc3R1dnd4eXqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEBAQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/8QAtREAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJBUQdhcRMiMoEIFEKRobHBCSMzUvAVYnLRChYkNOEl8RcYGRomJygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6goOEhYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk5ebn6Onq8vP09fb3+Pn6/9oADAMBAAIRAxEAPwDBooor6g8E/9k=')

def teacher(value):
    if value!='Bearer teacher':raise HTTPException(401,'Teacher required')

class VideoTest(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.path=Path(self.temp.name)/'test.sqlite3'
        self.router=create_video_router(teacher,self.path)
        self.store=self.router.video_store
        self.now=100.0;self.store.clock=lambda:self.now
        app=FastAPI();app.include_router(self.router)
        self.client=TestClient(app)
    def tearDown(self):
        self.client.close();self.temp.cleanup()
    def register(self):
        response=self.client.post('/api/v1/video/sources',json={'name':'Lab camera'},headers={'Authorization':'Bearer teacher'})
        self.assertEqual(response.status_code,200)
        return response.json()

    def test_platform_viewer_status_and_expiry(self):
        source=self.register()
        url=f"/api/v1/video/sources/{source['id']}/status.json"
        self.assertFalse(self.client.get(url).json()['stream_ready'])
        self.accept(source)
        status=self.client.get(url).json()
        self.assertTrue(status['stream_ready'])
        self.assertEqual(status['frame_seq'],1)
        self.now+=4
        self.assertFalse(self.client.get(url).json()['stream_ready'])
        self.assertEqual(self.client.get('/api/v1/video/sources/missing/status.json').status_code,404)
    def headers(self,source,**overrides):
        result={'Content-Type':'image/jpeg','X-Upload-Key':source['upload_key'],
                'X-Frame-Seq':'1','X-Frame-Id':'frame.1','X-Frame-Boot':'boot-1','X-Frame-Age-Ms':'0'}
        result.update(overrides);return result
    def accept(self,source,seq=1,boot='boot-1',age=0):
        return self.store.accept(source['id'],source['upload_key'],JPEG,boot,seq,f'frame.{seq}',age)
    def test_registration_and_upload_auth_hash_only(self):
        self.assertEqual(self.client.post('/api/v1/video/sources',json={'name':'x'}).status_code,401)
        source=self.register()
        with closing(sqlite3.connect(self.path)) as db:
            saved=db.execute('SELECT upload_hash FROM video_sources').fetchone()[0]
            self.assertNotEqual(saved,source['upload_key'])
        listing=self.client.get('/api/v1/video/sources').text
        self.assertNotIn(source['upload_key'],listing);self.assertNotIn(saved,listing)
        path=source['upload_path']
        self.assertEqual(self.client.post(path,content=JPEG,headers=self.headers(source,**{'X-Upload-Key':'wrong'})).status_code,401)
        self.assertEqual(self.client.post(path,content=JPEG,headers=self.headers(source)).status_code,200)
        self.assertTrue(self.client.get('/api/v1/video/sources').json()['sources'][0]['available'])
    def test_jpeg_headers_limits_and_expiry_input(self):
        source=self.register();path=source['upload_path']
        self.assertEqual(jpeg_dimensions(JPEG),(16,12))
        for body in (b'not jpeg',JPEG[:-2],JPEG.replace(b'\xff\xc0',b'\xff\xc2',1)):
            self.assertEqual(self.client.post(path,content=body,headers=self.headers(source)).status_code,422)
        self.assertEqual(self.client.post(path,content=b'x'*(MAX_BYTES+1),headers=self.headers(source)).status_code,413)
        for key,value in [('X-Frame-Seq','-1'),('X-Frame-Seq','4294967296'),('X-Frame-Id','bad/path')]:
            self.assertEqual(self.client.post(path,content=JPEG,headers=self.headers(source,**{key:value})).status_code,422)
        self.assertEqual(self.client.post(path,content=JPEG,headers=self.headers(source,**{'X-Frame-Age-Ms':'3000'})).status_code,409)
    def test_duplicate_does_not_renew_and_boot_replay_is_rejected(self):
        source=self.register();self.accept(source)
        captured=self.store.frame(source['id']).captured
        self.now+=1
        with self.assertRaises(HTTPException):self.accept(source)
        self.assertEqual(self.store.frame(source['id']).captured,captured)
        with self.assertRaises(HTTPException):self.accept(source,boot='boot-2')
        self.now+=3
        self.assertIsNone(self.store.frame(source['id']))
        self.accept(source,boot='boot-2')
        self.now+=4
        with self.assertRaises(HTTPException):self.accept(source,seq=2,boot='boot-1')
        reopened=VideoStore(self.path)
        with self.assertRaises(HTTPException):reopened.accept(source['id'],source['upload_key'],JPEG,'boot-1',5,'old',0)
    def test_source_and_viewer_limits_and_bounded_cache(self):
        sources=[self.register() for _ in range(8)]
        response=self.client.post('/api/v1/video/sources',json={'name':'ninth'},headers={'Authorization':'Bearer teacher'})
        self.assertEqual(response.status_code,409)
        for source in sources:self.accept(source)
        self.assertEqual(len(self.store.frames),8)
        leases=[self.store.acquire(sources[0]['id']) for _ in range(4)]
        with self.assertRaises(HTTPException):self.store.acquire(sources[0]['id'])
        for source in sources[1:4]:leases.extend(self.store.acquire(source['id']) for _ in range(4))
        with self.assertRaises(HTTPException):self.store.acquire(sources[4]['id'])
        for lease in leases:lease.close();lease.close()
        self.assertEqual(sum(self.store.viewers.values()),0)
        self.now+=4;self.store.sources();self.assertFalse(self.store.frames)
    def test_async_stream_no_replay_expiry_and_cancel_cleanup(self):
        source=self.register()
        class Request:
            async def is_disconnected(self):return False
        async def run():
            self.accept(source)
            lease=self.store.acquire(source['id'])
            stream=stream_frames(self.store,source['id'],Request(),lease)
            first=await anext(stream)
            self.assertIn(b'--frame\r\nContent-Type: image/jpeg',first)
            next_frame=asyncio.create_task(anext(stream))
            await asyncio.sleep(.07)
            self.assertFalse(next_frame.done())
            self.accept(source,seq=2)
            self.assertIn(b'X-Frame-Seq: 2',await asyncio.wait_for(next_frame,.5))
            await stream.aclose()
            self.assertFalse(self.store.viewers)
            self.accept(source,seq=3,age=2850)
            await asyncio.sleep(.2)
            self.assertNotIn(source['id'],self.store.frames)
        asyncio.run(run())

if __name__=='__main__':unittest.main()
