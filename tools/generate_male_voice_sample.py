"""Generate a UTF-8 Chinese male narration sample with the local Kokoro model."""
from pathlib import Path
import sys
import wave

import numpy as np

ROOT = Path(r"C:\Users\1\Desktop\ESP\labguardian_p4")
sys.path.insert(0, str(ROOT / ".video_tools" / "site-packages"))

from kokoro_onnx import Kokoro
from misaki.zh import ZHG2P

MODEL = ROOT / ".video_tools" / "kokoro" / "kokoro-v1.0.onnx"
VOICES = ROOT / ".video_tools" / "kokoro" / "voices-v1.0.bin"
OUTPUT = ROOT / ".contest_video" / "male_voice_listen.wav"


def main() -> None:
    text = "大家好，我是小安。现在为你介绍，小安实验智护系统。"
    phonemes, _ = ZHG2P(version="1.1")(text)
    if not phonemes or "?" in phonemes:
        raise RuntimeError(f"Chinese phonemization failed: {phonemes!r}")

    speaker = Kokoro(str(MODEL), str(VOICES))
    audio, sample_rate = speaker.create(
        phonemes, voice="zm_yunxi", speed=0.92, is_phonemes=True
    )
    pcm = (np.clip(audio, -1, 1) * 32767).astype("<i2").tobytes()
    with wave.open(str(OUTPUT), "wb") as output:
        output.setnchannels(1)
        output.setsampwidth(2)
        output.setframerate(sample_rate)
        output.writeframes(pcm)
    print(f"created {OUTPUT} ({len(audio) / sample_rate:.2f}s)")


if __name__ == "__main__":
    main()
