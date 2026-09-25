"""Bounded WiFi JPEG uplink to the platform; disabled until configured."""
import re
import math
import socket
import threading
import time
from urllib.parse import urlsplit

MAX_BYTES=192*1024
TTL_MS=3000
TOKEN=re.compile(r'^[A-Za-z0-9_.-]{1,48}$')

def _make_client(interface):
    import requests
    from requests.adapters import HTTPAdapter
    from urllib3.connection import HTTPConnection
    if not hasattr(socket,'SO_BINDTODEVICE'):
        raise RuntimeError('WiFi interface binding is unavailable')
    class WifiAdapter(HTTPAdapter):
        def init_poolmanager(self,connections,maxsize,block=False,**kwargs):
            kwargs['socket_options']=HTTPConnection.default_socket_options+[
                (socket.SOL_SOCKET,socket.SO_BINDTODEVICE,(interface+'\0').encode('ascii'))]
            return super().init_poolmanager(connections,maxsize,block=block,**kwargs)
    client=requests.Session();client.trust_env=False
    client.mount('http://',WifiAdapter());client.mount('https://',WifiAdapter())
    return client

class WifiUplink:
    def __init__(self, config=None):
        config=config or {}
        self.enabled=config.get('enabled') is True
        self._condition=threading.Condition()
        self._pending=None
        self._closed=False
        self._uploaded=self._dropped=self._failures=0
        self._last_status=0
        self._thread=None
        if not self.enabled:return
        origin=config.get('gateway_url','').rstrip('/')
        parsed=urlsplit(origin)
        source=config.get('source_id','')
        key=config.get('upload_key','')
        self._interface=config.get('interface','wlan0')
        if (parsed.scheme not in ('http','https') or not parsed.hostname or parsed.username or
                parsed.password or parsed.path or parsed.query or parsed.fragment or
                not re.fullmatch(r'[a-f0-9]{24}',source) or
                not isinstance(key,str) or not 32<=len(key)<=128 or not key.isascii() or
                not isinstance(self._interface,str) or not re.fullmatch(r'[A-Za-z0-9_.-]{1,15}',self._interface)):
            raise ValueError('Invalid WiFi uplink origin/source/key configuration')
        self._url=origin+'/api/v1/video/sources/'+source+'/frame'
        self._key=key
        self._thread=threading.Thread(target=self._run,daemon=True,name='jpeg-uplink')
        self._thread.start()

    def submit(self,jpeg,frame_id,seq,captured_at,boot_id):
        if not self.enabled:return False
        if (not isinstance(jpeg,bytes) or not 16<=len(jpeg)<=MAX_BYTES or
                jpeg[:2]!=b'\xff\xd8' or jpeg[-2:]!=b'\xff\xd9' or
                not isinstance(frame_id,str) or not isinstance(boot_id,str) or
                not TOKEN.fullmatch(frame_id) or not TOKEN.fullmatch(boot_id) or
                not isinstance(captured_at,(int,float)) or not math.isfinite(captured_at) or
                type(seq) is not int or not 0<seq<=0xffffffff):
            return False
        with self._condition:
            if self._closed:return False
            if self._pending is not None:self._dropped+=1
            self._pending=(jpeg,frame_id,seq,captured_at,boot_id)
            self._condition.notify()
        return True

    def stats(self):
        with self._condition:
            return {'enabled':self.enabled,'uploaded':self._uploaded,'dropped':self._dropped,
                    'failures':self._failures,'last_status':self._last_status}

    def _run(self):
        try:
            client=_make_client(self._interface)
        except Exception:
            with self._condition:self._failures+=1
            return
        next_send=0.0
        try:
            while True:
                with self._condition:
                    while not self._closed and (self._pending is None or time.monotonic()<next_send):
                        delay=max(.01,next_send-time.monotonic()) if self._pending else None
                        self._condition.wait(timeout=delay)
                    if self._closed:return
                    jpeg,frame_id,seq,captured_at,boot_id=self._pending
                    self._pending=None
                age=int((time.monotonic()-captured_at)*1000)
                if age<0 or age>=TTL_MS:
                    with self._condition:self._dropped+=1
                    continue
                status=0
                try:
                    response=client.post(self._url,data=jpeg,headers={
                        'Content-Type':'image/jpeg','X-Upload-Key':self._key,
                        'X-Frame-Id':frame_id,'X-Frame-Seq':str(seq),
                        'X-Frame-Age-Ms':str(age),'X-Frame-Boot':boot_id,
                    },timeout=(1.0,1.5),allow_redirects=False)
                    status=response.status_code
                    response.close()
                except Exception:
                    pass  # No credential-bearing request/exception is logged.
                with self._condition:
                    self._last_status=status
                    if status==200:self._uploaded+=1
                    else:self._failures+=1
                next_send=time.monotonic()+(.5 if status==200 else 2.0)
        finally:
            client.close()

    def close(self):
        with self._condition:
            self._closed=True
            self._pending=None
            self._condition.notify_all()
        if self._thread:self._thread.join(timeout=3.0)
