"""Bounded WiFi preview server; capture and uploading run independently."""
import hmac
import json
import math
import socket
from http.server import BaseHTTPRequestHandler, HTTPServer
from socketserver import ThreadingMixIn
import threading
import time

FRAME_PORT = 41044
VIDEO_PORT = 41043
MAX_FRAME_BYTES = 192 * 1024
MAX_FRAME_AGE_MS = 3000
MAX_WIDTH, MAX_HEIGHT = 640, 480


def _token(value, size):
    return isinstance(value, str) and 0 < len(value) < size and all(
        c.isascii() and (c.isalnum() or c in '-_.') for c in value)


def bind_device(sock, interface):
    """Fail closed if the requested Linux interface cannot be pinned."""
    if interface is None:  # Explicit host-test/loopback callers only.
        return
    if not hasattr(socket, 'SO_BINDTODEVICE'):
        raise OSError('SO_BINDTODEVICE unavailable; no alternate network is used')
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, interface.encode('ascii') + b'\0')


class FrameCache:
    def __init__(self, node_id, boot_id, clock=time.monotonic, require_session=False):
        if not _token(node_id, 33) or not _token(boot_id, 33):
            raise ValueError('invalid node/boot identifier')
        self.node_id, self.boot_id = node_id, boot_id
        self._clock, self.require_session = clock, require_session
        self._lock = threading.Lock()
        self._session, self._frame = '', None

    def set_session(self, session):
        if session and not _token(session, 33):
            raise ValueError('invalid session')
        with self._lock:
            if session != self._session:
                self._session, self._frame = session, None

    def publish(self, jpeg, *, session='', frame_id, seq, request_id, width, height, captured_at):
        if not isinstance(jpeg, bytes) or not 4 <= len(jpeg) <= MAX_FRAME_BYTES:
            raise ValueError('invalid JPEG byte count')
        if jpeg[:2] != b'\xff\xd8' or jpeg[-2:] != b'\xff\xd9':
            raise ValueError('invalid JPEG markers')
        if any(type(v) is not int for v in (seq, request_id, width, height)) or not (
                1 <= width <= MAX_WIDTH and 1 <= height <= MAX_HEIGHT
                and 0 < seq < 0xFFFFFFFF and 0 <= request_id <= 0xFFFFFFFF):
            raise ValueError('invalid frame dimensions/sequence/request')
        if not _token(frame_id, 49) or not isinstance(captured_at, (int, float)) or not math.isfinite(captured_at) or captured_at < 0 or captured_at > self._clock():
            raise ValueError('invalid frame identity/time')
        with self._lock:
            if self.require_session and (not session or session != self._session):
                return False
            if self._frame is not None and seq <= self._frame['seq']:
                return False
            self._frame = dict(jpeg=jpeg, frame_id=frame_id, seq=seq, request_id=request_id,
                               width=width, height=height, captured_at=captured_at)
        return True

    def _fresh_locked(self):
        item = self._frame
        if item is None:
            return None, None
        elapsed = self._clock() - item['captured_at']
        if elapsed < 0 or elapsed * 1000 > MAX_FRAME_AGE_MS:
            return None, None
        return item, int(elapsed * 1000)

    def status(self):
        with self._lock:
            item, age = self._fresh_locked()
            return {'stream_ready': item is not None, 'frame_age_ms': age,
                    'frame_seq': self._frame['seq'] if self._frame else 0,
                    'frame_id': item['frame_id'] if item else '', 'boot_id': self.boot_id}

    def response(self, session=''):
        with self._lock:
            if self.require_session and (not self._session or not isinstance(session, str) or not session.isascii()
                                         or not hmac.compare_digest(session, self._session)):
                return 403, {}, b''
            item, age = self._fresh_locked()
            if item is None:
                return 503, {}, b''
            headers = {'Content-Type': 'image/jpeg', 'Cache-Control': 'no-store',
                       'X-Maix-Node': self.node_id, 'X-Maix-Boot': self.boot_id,
                       'X-Maix-Session': self._session, 'X-Maix-Frame': item['frame_id'],
                       'X-Maix-Seq': str(item['seq']), 'X-Maix-Request': str(item['request_id']),
                       'X-Maix-Age-Ms': str(age), 'X-Maix-Width': str(item['width']),
                       'X-Maix-Height': str(item['height'])}
            return 200, headers, item['jpeg']


class _BoundedHTTP(ThreadingMixIn, HTTPServer):
    daemon_threads = True
    block_on_close = False
    request_queue_size = 4

    def __init__(self, address, handler, interface=None, clients=4):
        if not address[0] or address[0] == '0.0.0.0':
            raise ValueError('an explicit interface IPv4 is required')
        self._slots = threading.BoundedSemaphore(clients)
        self.stopping = threading.Event()
        super().__init__(address, handler, bind_and_activate=False)
        try:
            bind_device(self.socket, interface)
            self.server_bind()
            self.server_activate()
        except Exception:
            self.server_close()
            raise

    def get_request(self):
        connection, address = super().get_request()
        connection.settimeout(0.8)
        return connection, address

    def process_request(self, request, client_address):
        if not self._slots.acquire(blocking=False):
            self.shutdown_request(request)
            return
        try:
            super().process_request(request, client_address)
        except Exception:
            self._slots.release()
            raise

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self._slots.release()

    def handle_error(self, request, client_address):
        pass  # A broken/slow viewer never owns the camera loop.


class _Server:
    def start(self):
        self.thread = threading.Thread(target=self.server.serve_forever,
                                       kwargs={'poll_interval': 0.1}, daemon=True)
        self.thread.start()

    def close(self):
        self.server.stopping.set()
        if getattr(self, 'thread', None) and self.thread.is_alive():
            self.server.shutdown()
            self.thread.join(timeout=1.0)
        self.server.server_close()


class WifiVideoServer(_Server):
    """Trusted LAN MJPEG preview and CORS status."""
    def __init__(self, cache, host, port=VIDEO_PORT, interface=None, fps=3):
        if cache.require_session or not 2 <= fps <= 5:
            raise ValueError('WiFi needs its own session-free cache and 2..5 fps')
        class Handler(BaseHTTPRequestHandler):
            protocol_version = 'HTTP/1.0'

            def plain(self, code, body=b'', content='text/plain'):
                self.send_response(code)
                self.send_header('Content-Type', content)
                self.send_header('Cache-Control', 'no-store')
                self.send_header('Access-Control-Allow-Origin', '*')
                self.send_header('Content-Length', str(len(body)))
                self.send_header('Connection', 'close')
                self.end_headers()
                if body:
                    self.wfile.write(body)

            def do_GET(self):
                if self.path == '/status.json':
                    self.plain(200, json.dumps(cache.status(), separators=(',', ':')).encode(), 'application/json')
                    return
                if self.path != '/stream.mjpg':
                    self.plain(404)
                    return
                if cache.response()[0] != 200:
                    self.plain(503)
                    return
                self.send_response(200)
                self.send_header('Content-Type', 'multipart/x-mixed-replace; boundary=maixframe')
                self.send_header('Cache-Control', 'no-store, no-cache')
                self.send_header('Access-Control-Allow-Origin', '*')
                self.send_header('Connection', 'close')
                self.end_headers()
                last_seq = None
                while not self.server.stopping.is_set():
                    code, headers, jpeg = cache.response()
                    if code != 200:
                        break  # Never replay an expired frame as live video.
                    if headers['X-Maix-Seq'] != last_seq:
                        self.wfile.write(('--maixframe\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n\r\n' % len(jpeg)).encode())
                        self.wfile.write(jpeg)
                        self.wfile.write(b'\r\n')
                        self.wfile.flush()
                        last_seq = headers['X-Maix-Seq']
                        self.server.stopping.wait(1.0 / fps)
                    else:
                        self.server.stopping.wait(0.05)

            def log_message(self, *args):
                pass
        self.server = _BoundedHTTP((host, port), Handler, interface, clients=4)
