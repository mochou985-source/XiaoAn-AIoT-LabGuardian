"""Validate the shipped WAV and embedded PCM without playing audio or calling APIs."""
import hashlib
import json
from pathlib import Path
import struct
import wave

root = Path(__file__).resolve().parents[3]
assets = root / 'components/wake_reply/assets'
metadata = json.loads((assets / 'wake_reply.json').read_text(encoding='utf-8'))
pcm = (assets / 'wake_reply.pcm').read_bytes()
with wave.open(str(root / 'tools/wake_reply/wake_reply.wav'), 'rb') as wav:
    assert (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) == (1, 2, 24000)
    assert wav.readframes(wav.getnframes()) == pcm
assert metadata['sample_rate'] == 24000
assert metadata['channels'] == 1 and metadata['sample_bits'] == 16
assert metadata['bytes'] == len(pcm) and len(pcm) % 2 == 0
assert 4800 <= len(pcm) <= 144000
assert metadata['sha256'] == hashlib.sha256(pcm).hexdigest()
assert metadata['duration_ms'] == len(pcm) * 1000 // 48000
samples = struct.unpack('<%dh' % (len(pcm) // 2), pcm)
peak = max(abs(sample) for sample in samples)
rms = (sum(sample * sample for sample in samples) / len(samples)) ** 0.5
assert peak >= 256 and rms >= 50
print('PASS: WAV equals embedded PCM; 24kHz/16-bit/mono; length, SHA256 and non-silence verified')
