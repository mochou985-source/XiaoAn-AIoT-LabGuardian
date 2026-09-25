"""MaixCAM Pro WiFi camera: live JPEG uplink, platform periodic visual review."""
import ipaddress
import json
import math
import os
import socket
import struct
import time
import uuid
from frame_server import FrameCache, WifiVideoServer, MAX_WIDTH, MAX_HEIGHT

def token(value, size=33):
    return isinstance(value, str) and 0 < len(value) < size and all(
        c.isascii() and (c.isalnum() or c in '-_.') for c in value)

def validate_config(config):
    if not isinstance(config, dict) or not token(config.get('node_id')):
        raise ValueError('node_id must be an ASCII token')
    if not token(config.get('wifi_interface', 'wlan0'), 16):
        raise ValueError('Invalid WiFi interface')
    for name, default, low, high in [('capture_fps',3,2,5), ('jpeg_quality',70,30,90),
            ('camera_width',320,1,MAX_WIDTH), ('camera_height',240,1,MAX_HEIGHT),
            ('wifi_video_port',41043,1024,65535)]:
        value=config.get(name,default)
        if type(value) is not int or not low <= value <= high:
            raise ValueError('Invalid '+name)
    return config

def interface_ipv4(name):
    """Read the real Linux interface address/netmask, never guess a default IP."""
    import fcntl
    query = struct.pack('256s', name.encode('ascii'))
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        address = socket.inet_ntoa(fcntl.ioctl(probe.fileno(), 0x8915, query)[20:24])
        netmask = socket.inet_ntoa(fcntl.ioctl(probe.fileno(), 0x891B, query)[20:24])
    network = ipaddress.IPv4Network(address + '/' + netmask, strict=False)
    if address == '0.0.0.0' or network.prefixlen == 0:
        raise OSError('interface does not have a usable IPv4 address')
    return {'ip': address, 'netmask': netmask, 'broadcast': str(network.broadcast_address)}


def resolve_interface(config, role, reader=interface_ipv4):
    name = config.get(role + '_interface', 'wlan0')
    actual = reader(name)
    configured = config.get(role + '_ip', '')
    if configured and configured != actual['ip']:
        raise OSError(role + '_ip does not belong to the configured interface')
    return dict(actual, interface=name)


def main():
    from maix import app, camera, display

    config_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'config.json')
    with open(config_path, 'r', encoding='utf-8') as file:
        config = validate_config(json.load(file))
    boot_id = uuid.uuid4().hex
    video_cache = FrameCache(config['node_id'], boot_id, require_session=False)
    wifi = None
    wifi_info = None
    uploader = None
    try:
        from wifi_uplink import WifiUplink
        uplink_config = dict(config.get('wifi_uplink', {}))
        uplink_config.setdefault('interface', config.get('wifi_interface', 'wlan0'))
        uploader = WifiUplink(uplink_config)
    except (ImportError, ValueError) as exc:
        print('Optional WiFi uplink disabled:', type(exc).__name__)
    cam = screen = None
    if config.get('display', True):
        try:
            screen = display.Display()
        except Exception:
            print('Display unavailable; capture can continue')
    frame = 0
    next_network = next_camera = 0.0
    period = 1.0 / config.get('capture_fps', 3)
    try:
        while not app.need_exit():
            started = time.monotonic()
            if started >= next_network:
                next_network = started + 2.0
                try:
                    info = resolve_interface(config, 'wifi')
                    if wifi and info != wifi_info:
                        wifi.close(); wifi = None
                    if wifi is None:
                        wifi = WifiVideoServer(video_cache, info['ip'], config.get('wifi_video_port', 41043),
                                               info['interface'], config.get('capture_fps', 3))
                        wifi.start(); wifi_info = info
                        print('WiFi-only video: http://%s:%s/stream.mjpg' % (info['ip'], config.get('wifi_video_port', 41043)))
                except (OSError, ValueError, ImportError):
                    if wifi:
                        wifi.close(); wifi = None
                    wifi_info = None
            if cam is None and started >= next_camera:
                next_camera = started + 5
                try:
                    cam = camera.Camera(config.get('camera_width', 320), config.get('camera_height', 240), buff_num=1)
                except Exception:
                    print('Camera unavailable; retrying without inventing an image')
            img = None
            captured_at = time.monotonic()
            if cam is not None:
                try:
                    img = cam.read()
                except Exception:
                    try:
                        cam.close()
                    except Exception:
                        pass
                    cam = None
            if img is not None:
                try:
                    preview = img
                    scale = min(1.0, MAX_WIDTH / img.width(), MAX_HEIGHT / img.height())
                    if scale < 1:
                        preview = img.resize(max(1, int(img.width()*scale)), max(1, int(img.height()*scale)))
                    jpeg = preview.to_jpeg(quality=int(config.get('jpeg_quality', 70))).to_bytes(copy=True)
                    frame += 1
                    if frame >= 0xFFFFFFFF:
                        raise RuntimeError('frame sequence exhausted; restart camera app')
                    meta = dict(frame_id=boot_id[:8]+'.'+str(frame), seq=frame,
                                width=preview.width(), height=preview.height(), captured_at=captured_at)
                    video_cache.publish(jpeg, request_id=0, **meta)
                    if wifi_info is not None and uploader is not None:
                        uploader.submit(jpeg, meta['frame_id'], frame, captured_at, boot_id)
                except Exception as exc:
                    print('JPEG unavailable:', type(exc).__name__)
                if screen is not None:
                    try:
                        screen.show(img)
                    except Exception:
                        screen = None
            time.sleep(max(.005, period - (time.monotonic() - started)))
    finally:
        if wifi:
            wifi.close()
        if uploader is not None:
            uploader.close()
        if cam is not None:
            cam.close()


if __name__ == '__main__':
    main()
