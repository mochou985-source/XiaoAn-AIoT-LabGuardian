"""Manual S3 UART1 probe: reads real frames and sends PING only, never actuator commands.

Use a separate 3.3 V USB-UART adapter on GPIO43/44 with P4 disconnected.
The S3 native USB console is a different interface and is NOT the UART1 link.
"""
import argparse
import json
import secrets
import time

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port',required=True,help='USB-UART adapter COM port, not the native S3 USB console')
    parser.add_argument('--seconds',type=float,default=10)
    args=parser.parse_args()
    if not 3<=args.seconds<=60:parser.error('--seconds must be in 3..60')
    import serial
    nonce=secrets.randbelow(0xFFFFFFFF-1)+1
    valid_frames=0;matched_pong=False;last_seq=None
    device=serial.Serial(port=None,baudrate=115200,bytesize=8,parity='N',stopbits=1,timeout=.2)
    device.dtr=False;device.rts=False;device.port=args.port
    with device:
        until=time.monotonic()+args.seconds
        next_ping=0.0
        while time.monotonic()<until:
            now=time.monotonic()
            if now>=next_ping:
                device.write(f'CMD:PING:{nonce}\r\n'.encode('ascii'))
                next_ping=now+2
            raw=device.read_until(b'\n',512)
            if raw.strip()==f'PONG:{nonce}'.encode('ascii'):
                matched_pong=True
                print('Matched PONG: S3 received this PING and replied on UART1')
                continue
            try:frame=json.loads(raw)
            except (ValueError,UnicodeError):continue
            if not isinstance(frame,dict):continue
            seq=frame.get('s3_seq');uptime=frame.get('s3_uptime_ms')
            if type(seq) is not int or type(uptime) is not int:continue
            if not 0<=seq<=0xFFFFFFFF or not 0<=uptime<=0xFFFFFFFF:continue
            if last_seq is not None and not 0 < ((seq-last_seq)&0xFFFFFFFF) < 0x80000000:continue
            last_seq=seq;valid_frames+=1
            print('Fresh frame:',{key:frame.get(key) for key in
                  ('s3_seq','s3_uptime_ms','s3_quality_flags','s3_warmup_pct')})
    print(f'Result: increasing sensor frames={valid_frames}, matched_pong={matched_pong}')
    raise SystemExit(0 if valid_frames>=2 and matched_pong else 1)

if __name__=='__main__':main()
