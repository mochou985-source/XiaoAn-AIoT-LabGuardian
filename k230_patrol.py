"""
LabGuardian K230 patrol camera -- LCD preview + USB CDC evidence frame.

The LCD preview remains on the hardware video layer, so the local K230 screen
is smooth.  A second camera channel periodically compresses a real sensor
snapshot to JPEG and emits it over the USB CDC console as K230_IMG_* base64
lines.  ESP32-P4 parses that text stream and caches the latest patrol image.

Install as /sdcard/main.py (CanMV IDE or CanMV VS Code: Save as main.py).
"""

from media.sensor import *
from media.display import *
from media.media import *
import os
import time
import gc
import ubinascii


DISPLAY_W = 800
DISPLAY_H = 480
IDE_W = 640
IDE_H = 384
IDE_JPEG_QUALITY = 60
IDE_PUBLISH_EVERY_MS = 6000
IDE_FAIL_BACKOFF_MS = 6000
AE_SETTLE_MS = 1500
CDC_B64_CHUNK = 768


print("K230_BOOT: main.py entered")
sensor = None
display_started = False
media_started = False

try:
    try:
        os.exitpoint(os.EXITPOINT_ENABLE)
    except Exception:
        pass

    print("K230_BOOT: camera init")
    sensor = Sensor(id=2)
    sensor.reset()
    try:
        sensor.auto_exposure(True)
    except Exception as exc:
        print("K230_WARN: auto exposure setup skipped:", exc)
    sensor.set_framesize(width=DISPLAY_W, height=DISPLAY_H,
                         chn=CAM_CHN_ID_0)
    sensor.set_pixformat(Sensor.YUV420SP, chn=CAM_CHN_ID_0)

    # Channel 0 is a direct media pipeline for the built-in LCD.
    preview_info = sensor.bind_info(x=0, y=0, chn=CAM_CHN_ID_0)
    Display.bind_layer(**preview_info, layer=Display.LAYER_VIDEO1)

    # Channel 1 is the explicit USB CDC evidence source.  It is kept separate
    # from the LCD channel so JPEG compression cannot disturb local preview.
    sensor.set_framesize(width=IDE_W, height=IDE_H,
                         chn=CAM_CHN_ID_1)
    # CanMV's official multi-channel examples keep VIDEO on YUV420SP, but use
    # an RGB channel for snapshot().  YUV420SP on CHN1 can raise
    # "sensor snapshot chn(1) failed(3)" on LCKFB/CanMV K230.
    sensor.set_pixformat(Sensor.RGB888, chn=CAM_CHN_ID_1)

    # Do not mirror the LCD itself to IDE/USBDBG.  P4 gets JPEGs from the CDC
    # text stream, avoiding IDE/USBDBG attach commands that interrupt main.py
    # on older CanMV K230 firmware.
    Display.init(Display.ST7701, width=DISPLAY_W, height=DISPLAY_H,
                 to_ide=False, quality=IDE_JPEG_QUALITY)
    display_started = True

    # Match the producer rate to the LCD.  This is the same throttle used by
    # Canaan's official camera/display examples and prevents VB buffers from
    # building up when the display path is slower than the sensor.
    try:
        sensor._set_chn_fps(chn=CAM_CHN_ID_0, fps=Display.fps())
    except Exception:
        pass

    MediaManager.init()
    media_started = True
    sensor.run()
    time.sleep_ms(AE_SETTLE_MS)
    try:
        print("K230_AE:", sensor.auto_exposure(), "exposure_us:", sensor.exposure())
    except Exception:
        pass

    print("K230_READY: LCD preview 800x480 + USB CDC JPEG 640x384 low-rate")
    last_ide_ms = time.ticks_ms()
    next_ide_ms = last_ide_ms
    last_log_ms = last_ide_ms
    frames = 0
    snapshot_fail = 0
    while True:
        os.exitpoint()
        now = time.ticks_ms()
        if time.ticks_diff(now, next_ide_ms) >= 0:
            try:
                img = sensor.snapshot(chn=CAM_CHN_ID_1)
                jpeg = img.compress(quality=IDE_JPEG_QUALITY)
                b64 = ubinascii.b2a_base64(jpeg).decode().replace("\n", "")
                print("K230_IMG_BEGIN:%d:%d" % (len(jpeg), len(b64)))
                for i in range(0, len(b64), CDC_B64_CHUNK):
                    print("K230_IMG_DATA:" + b64[i:i + CDC_B64_CHUNK])
                    time.sleep_ms(2)
                print("K230_IMG_END")
                jpeg = None
                b64 = None
                img = None
                gc.collect()
                snapshot_fail = 0
                next_ide_ms = time.ticks_add(now, IDE_PUBLISH_EVERY_MS)
            except Exception as exc:
                snapshot_fail += 1
                if snapshot_fail == 1 or snapshot_fail % 10 == 0:
                    print("K230_WARN: CDC snapshot skipped:", exc)
                gc.collect()
                next_ide_ms = time.ticks_add(now, IDE_FAIL_BACKOFF_MS)
            last_ide_ms = now
            frames += 1
            if frames % 40 == 0:
                gc.collect()
        if time.ticks_diff(now, last_log_ms) >= 5000:
            print("K230_ALIVE: USB CDC JPEG publishing")
            last_log_ms = now
        time.sleep_ms(20)

except Exception as exc:
    msg = str(exc)
    if "IDE interrupt" in msg or "interrupt" in msg:
        # CanMV IDE/USBDBG may interrupt an auto-started main.py before a host
        # launches a replacement SCRIPT_EXEC.  Do not trap that in a permanent
        # loop, otherwise P4 can enumerate CDC but cannot restart/capture.
        print("K230_STOP: IDE interrupt")
        raise
    print("K230_FATAL:", exc)
finally:
    if sensor is not None:
        try:
            sensor.stop()
        except Exception:
            pass
    if display_started:
        try:
            Display.deinit()
        except Exception:
            pass
    time.sleep_ms(100)
    if media_started:
        try:
            MediaManager.deinit()
        except Exception:
            pass
