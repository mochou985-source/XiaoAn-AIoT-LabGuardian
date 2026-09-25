"""One-time build asset generation. Never log API keys or response bodies."""
import argparse
import base64
import hashlib
import io
import json
import re
import struct
import urllib.error
import urllib.request
import wave
from pathlib import Path

VOICE = "冰糖"
STYLE = "中文女声，像现场实验助教。语速稍快，咬字清楚，不要拖腔，不要夸张情绪；数字和单位按口语自然读。"

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--config', required=True)
    parser.add_argument('--out', required=True)
    parser.add_argument('--host', choices=('api.xiaomimimo.com', 'token-plan-cn.xiaomimimo.com', 'token-plan-global.xiaomimimo.com'))
    parser.add_argument('--direct', action='store_true', help='Use direct TLS when the desktop proxy cannot reach Token Plan')
    args = parser.parse_args()
    config = Path(args.config).read_text(encoding='utf-8-sig')
    def macro(name):
        match = re.search(r'^\s*#define\s+' + name + r'\s+"([^"\r\n]+)"', config, re.M)
        if not match:
            raise SystemExit('Required MiMo configuration is missing')
        return match.group(1)
    host = args.host or macro('CFG_MIMO_API_HOST')
    if host not in ('api.xiaomimimo.com', 'token-plan-cn.xiaomimimo.com', 'token-plan-global.xiaomimimo.com'):
        raise SystemExit('Generation is restricted to the configured official MiMo host')
    request = urllib.request.Request('https://' + host + '/v1/chat/completions',
        data=json.dumps({'model': 'mimo-v2.5-tts',
                         'messages': [{'role':'user','content':STYLE},
                                      {'role':'assistant','content':'我在。'}],
                         'audio': {'format':'wav','voice':VOICE}}).encode('utf-8'),
        headers={'Content-Type':'application/json','api-key':macro('CFG_MIMO_API_KEY')})
    try:
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({})) if args.direct else urllib.request.build_opener()
        with opener.open(request, timeout=45) as response:
            raw = response.read(1024 * 1024 + 1)
    except urllib.error.HTTPError as exc:
        raise SystemExit('MiMo request HTTP status ' + str(exc.code)) from None
    except urllib.error.URLError as exc:
        raise SystemExit('MiMo connection failed: ' + type(exc.reason).__name__ + ': ' + str(exc.reason)) from None
    except Exception as exc:
        raise SystemExit('MiMo request failed: ' + type(exc).__name__) from None
    if len(raw) > 1024 * 1024:
        raise SystemExit('Response exceeds the asset generation limit')
    audio = base64.b64decode(json.loads(raw)['choices'][0]['message']['audio']['data'], validate=True)
    with wave.open(io.BytesIO(audio), 'rb') as wav:
        if (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) != (1,2,24000):
            raise SystemExit('Expected 24kHz 16-bit mono WAV')
        pcm = wav.readframes(wav.getnframes())
    if not 4800 <= len(pcm) <= 144000 or len(pcm) % 2:
        raise SystemExit('Expected short nonempty acknowledgement')
    samples = struct.unpack('<%dh' % (len(pcm)//2), pcm)
    peak = max(abs(sample) for sample in samples)
    rms = (sum(sample * sample for sample in samples) / len(samples)) ** 0.5
    if peak < 256 or rms < 50:
        raise SystemExit('Generated acknowledgement is silent')
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    (out/'wake_reply.pcm').write_bytes(pcm)
    (out/'wake_reply.wav').write_bytes(audio)
    metadata = {'text':'我在。','voice':VOICE,'model':'mimo-v2.5-tts',
                'sample_rate':24000,'channels':1,'sample_bits':16,
                'bytes':len(pcm),'duration_ms':len(pcm)*1000//48000,
                'sha256':hashlib.sha256(pcm).hexdigest(),'style':STYLE,
                'source':'https://mimo.mi.com/docs/zh-CN/quick-start/usage-guide/audio/speech-synthesis-v2.5'}
    (out/'wake_reply.json').write_text(json.dumps(metadata,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({key:metadata[key] for key in ('voice','bytes','duration_ms','sha256')},ensure_ascii=False))

if __name__ == '__main__':
    main()
