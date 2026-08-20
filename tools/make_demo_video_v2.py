from __future__ import annotations

import math
import shutil
import subprocess
import textwrap
import wave
from dataclasses import dataclass
from pathlib import Path

import cv2
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter


ROOT = Path(r"C:\Users\1\Desktop\ESP\labguardian_p4")
MEDIA = Path(r"E:\Data\baidu\视频")
OUT = ROOT / ".contest_video"
WORK = OUT / "v2_work"
FFMPEG = Path(r"E:\Proteus 8 Professional\BIN\ffmpeg.exe")

W, H = 1280, 720
FPS = 30
FONT = Path(r"C:\Windows\Fonts\msyh.ttc")
FONT_BOLD = Path(r"C:\Windows\Fonts\msyhbd.ttc")


def ensure() -> None:
    OUT.mkdir(exist_ok=True)
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)


def run(cmd: list[str]) -> None:
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def font(size: int, bold: bool = False) -> ImageFont.FreeTypeFont:
    return ImageFont.truetype(str(FONT_BOLD if bold else FONT), size=size)


def wrap_text(text: str, size: int, max_chars: int) -> list[str]:
    lines: list[str] = []
    for para in text.split("\n"):
        lines += textwrap.wrap(para, width=max_chars, break_long_words=False) or [""]
    return lines


def text_center(draw: ImageDraw.ImageDraw, xy: tuple[int, int], text: str, fnt, fill) -> None:
    box = draw.textbbox((0, 0), text, font=fnt)
    draw.text((xy[0] - (box[2] - box[0]) // 2, xy[1]), text, font=fnt, fill=fill)


def cover_resize(frame: np.ndarray) -> np.ndarray:
    h, w = frame.shape[:2]
    scale = max(W / w, H / h)
    nw, nh = int(w * scale), int(h * scale)
    resized = cv2.resize(frame, (nw, nh), interpolation=cv2.INTER_AREA)
    x = (nw - W) // 2
    y = (nh - H) // 2
    return resized[y:y + H, x:x + W]


def make_lower_third(frame: np.ndarray, title: str, subtitle: str = "") -> np.ndarray:
    img = Image.fromarray(cv2.cvtColor(frame, cv2.COLOR_BGR2RGB)).convert("RGBA")
    overlay = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(overlay)
    # subtle top label
    d.rounded_rectangle((34, 30, 430, 82), radius=18, fill=(9, 34, 72, 180), outline=(0, 190, 255, 180), width=2)
    d.text((58, 43), "小安实验智护系统 · 演示片段", font=font(24, True), fill=(235, 250, 255, 255))

    # blue centered subtitle bar near bottom
    bar_w = 1020
    bar_h = 88 if subtitle else 64
    x0 = (W - bar_w) // 2
    y0 = H - 126
    d.rounded_rectangle((x0, y0, x0 + bar_w, y0 + bar_h), radius=18,
                        fill=(16, 92, 185, 218), outline=(64, 203, 255, 210), width=2)
    f1 = font(30, True)
    text_center(d, (W // 2, y0 + 15), title, f1, (255, 255, 255, 255))
    if subtitle:
        f2 = font(21)
        text_center(d, (W // 2, y0 + 54), subtitle, f2, (222, 243, 255, 255))
    img.alpha_composite(overlay)
    return cv2.cvtColor(np.array(img.convert("RGB")), cv2.COLOR_RGB2BGR)


def slide_image(kind: str, title: str, bullets: list[str], badge: str = "") -> Path:
    bg = Image.new("RGB", (W, H), (7, 16, 34))
    d = ImageDraw.Draw(bg)
    # gradient bands
    for y in range(H):
        c = int(20 + 30 * y / H)
        d.line((0, y, W, y), fill=(7, 16 + c // 5, 34 + c))
    for r, color in [(520, (0, 98, 190, 55)), (340, (0, 210, 255, 45)), (220, (255, 183, 77, 32))]:
        layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        ld = ImageDraw.Draw(layer)
        ld.ellipse((W - r - 90, -r // 2, W + r // 2, r), fill=color)
        bg = Image.alpha_composite(bg.convert("RGBA"), layer).convert("RGB")
    d = ImageDraw.Draw(bg)
    d.rounded_rectangle((58, 48, 1222, 648), radius=34, fill=(255, 255, 255, 20),
                        outline=(97, 210, 255, 95), width=2)
    if badge:
        d.rounded_rectangle((86, 82, 86 + 22 * len(badge), 126), radius=14,
                            fill=(0, 124, 255), outline=(127, 229, 255), width=1)
        d.text((106, 90), badge, font=font(21, True), fill=(255, 255, 255))
    d.text((86, 146), title, font=font(48, True), fill=(245, 252, 255))
    d.line((88, 218, 1110, 218), fill=(0, 190, 255), width=3)
    y = 260
    for i, b in enumerate(bullets, start=1):
        d.rounded_rectangle((94, y - 2, 142, y + 44), radius=14, fill=(0, 122, 255))
        text_center(d, (118, y + 5), f"{i}", font(24, True), (255, 255, 255))
        for j, line in enumerate(wrap_text(b, 28, 28)):
            d.text((162, y + j * 40), line, font=font(30 if j == 0 else 27, j == 0),
                   fill=(235, 246, 255) if j == 0 else (196, 221, 238))
        y += 92
    d.text((86, 612), "AIoT = AI + Internet of Things，将感知、推理和执行连成闭环",
           font=font(23), fill=(151, 214, 255))
    path = WORK / f"slide_{kind}.png"
    bg.save(path, quality=95)
    return path


def image_slide_from_photo(src_name: str, title: str, subtitle: str, idx: int) -> Path:
    src = MEDIA / src_name
    im = Image.open(src).convert("RGB")
    iw, ih = im.size
    scale = max(W / iw, H / ih)
    im = im.resize((int(iw * scale), int(ih * scale)), Image.LANCZOS)
    im = im.crop(((im.width - W) // 2, (im.height - H) // 2, (im.width + W) // 2, (im.height + H) // 2))
    blur = im.filter(ImageFilter.GaussianBlur(16))
    bg = Image.blend(blur, Image.new("RGB", (W, H), (4, 12, 26)), 0.38)
    scale2 = min(1040 / iw, 500 / ih)
    fg = Image.open(src).convert("RGB").resize((int(iw * scale2), int(ih * scale2)), Image.LANCZOS)
    bg.paste(fg, ((W - fg.width) // 2, 88), None)
    d = ImageDraw.Draw(bg, "RGBA")
    d.rounded_rectangle((90, H - 138, W - 90, H - 58), radius=18, fill=(16, 92, 185, 225),
                        outline=(64, 203, 255, 220), width=2)
    text_center(d, (W // 2, H - 126), title, font(32, True), (255, 255, 255, 255))
    text_center(d, (W // 2, H - 82), subtitle, font(22), (222, 243, 255, 255))
    path = WORK / f"photo_{idx:02d}.png"
    bg.save(path, quality=95)
    return path


def speak(text: str, out_wav: Path) -> None:
    txt = out_wav.with_suffix(".txt")
    txt.write_text(text, encoding="utf-8")
    ps = rf"""
Add-Type -AssemblyName System.Speech
$s = New-Object System.Speech.Synthesis.SpeechSynthesizer
$s.SelectVoice('Microsoft Huihui Desktop')
$s.Rate = 1
$s.Volume = 95
$s.SetOutputToWaveFile('{out_wav}')
$t = Get-Content -Raw -Encoding UTF8 '{txt}'
$s.Speak($t)
$s.Dispose()
"""
    subprocess.run(["powershell", "-NoProfile", "-Command", ps], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def wav_duration(path: Path) -> float:
    with wave.open(str(path), "rb") as w:
        return w.getnframes() / float(w.getframerate())


def make_bgm(duration: float, out_wav: Path) -> None:
    sr = 44100
    n = int(duration * sr)
    t = np.arange(n, dtype=np.float32) / sr
    # unobtrusive tech-pad with slow pulse, generated locally to avoid copyright issues
    chords = [(261.63, 329.63, 392.00), (293.66, 369.99, 440.00), (246.94, 329.63, 392.00), (220.00, 293.66, 369.99)]
    audio = np.zeros(n, dtype=np.float32)
    block = sr * 4
    for i, chord in enumerate(chords * (n // (block * 4) + 2)):
        s = i * block
        e = min(n, s + block)
        if s >= n:
            break
        tt = t[:e - s]
        pad = sum(np.sin(2 * math.pi * f * tt) for f in chord) / len(chord)
        env = np.linspace(0, 1, min(4000, e - s), dtype=np.float32)
        seg = pad.astype(np.float32)
        seg[:len(env)] *= env
        audio[s:e] += seg * 0.075
    pulse = 0.5 + 0.5 * np.sin(2 * math.pi * 1.0 * t)
    audio += 0.018 * np.sin(2 * math.pi * 880 * t) * (pulse > 0.92)
    audio = np.clip(audio, -0.25, 0.25)
    pcm = (audio * 32767).astype("<i2")
    with wave.open(str(out_wav), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(pcm.tobytes())


def mix_audio(inputs: list[tuple[Path, float]], out_wav: Path) -> None:
    cmd = [str(FFMPEG), "-y"]
    filters = []
    labels = []
    for i, (p, vol) in enumerate(inputs):
        cmd += ["-i", str(p)]
        filters.append(f"[{i}:a]volume={vol}[a{i}]")
        labels.append(f"[a{i}]")
    filters.append("".join(labels) + f"amix=inputs={len(inputs)}:duration=longest:dropout_transition=0,aresample=44100[out]")
    cmd += ["-filter_complex", ";".join(filters), "-map", "[out]", "-ac", "2", "-ar", "44100", str(out_wav)]
    run(cmd)


def encode_image_segment(img: Path, audio: Path, out_mp4: Path, duration: float) -> None:
    run([
        str(FFMPEG), "-y", "-loop", "1", "-t", f"{duration:.3f}", "-i", str(img), "-i", str(audio),
        "-vf", f"scale={W}:{H},format=yuv420p",
        "-c:v", "libx264", "-preset", "veryfast", "-b:v", "2200k", "-r", str(FPS),
        "-c:a", "aac", "-b:a", "160k", "-shortest", "-movflags", "+faststart", str(out_mp4)
    ])


def render_video_frames(src: Path, out_silent: Path, start: float, duration: float, title: str, subtitle: str) -> None:
    cap = cv2.VideoCapture(str(src))
    src_fps = cap.get(cv2.CAP_PROP_FPS) or 30
    cap.set(cv2.CAP_PROP_POS_MSEC, start * 1000)
    proc = subprocess.Popen([
        str(FFMPEG), "-y", "-f", "rawvideo", "-pix_fmt", "bgr24", "-s", f"{W}x{H}",
        "-r", str(FPS), "-i", "-", "-an", "-c:v", "libx264", "-preset", "veryfast",
        "-b:v", "2300k", "-pix_fmt", "yuv420p", "-movflags", "+faststart", str(out_silent)
    ], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    assert proc.stdin is not None
    total = int(duration * FPS)
    for i in range(total):
        target_ms = (start + i / FPS) * 1000
        cap.set(cv2.CAP_PROP_POS_MSEC, target_ms)
        ok, frame = cap.read()
        if not ok:
            frame = np.zeros((H, W, 3), np.uint8)
        frame = cover_resize(frame)
        if i < total - FPS * 2:
            frame = make_lower_third(frame, title, subtitle)
        proc.stdin.write(frame.tobytes())
    proc.stdin.close()
    ret = proc.wait()
    cap.release()
    if ret != 0:
        raise RuntimeError(f"video render failed: {src}")


def extract_audio(src: Path, out_wav: Path, start: float, duration: float) -> bool:
    cmd = [str(FFMPEG), "-y", "-ss", f"{start:.3f}", "-t", f"{duration:.3f}", "-i", str(src),
           "-vn", "-ac", "2", "-ar", "44100", str(out_wav)]
    try:
        run(cmd)
        return out_wav.exists() and out_wav.stat().st_size > 1000
    except subprocess.CalledProcessError:
        return False


def encode_video_segment(src_name: str, start: float, duration: float, title: str, subtitle: str, idx: int) -> Path:
    src = MEDIA / src_name
    silent = WORK / f"seg_{idx:02d}_silent.mp4"
    src_audio = WORK / f"seg_{idx:02d}_src.wav"
    bgm = WORK / f"seg_{idx:02d}_bgm.wav"
    mixed = WORK / f"seg_{idx:02d}_mix.wav"
    out = WORK / f"seg_{idx:02d}.mp4"
    render_video_frames(src, silent, start, duration, title, subtitle)
    make_bgm(duration, bgm)
    if extract_audio(src, src_audio, start, duration):
        mix_audio([(src_audio, 1.0), (bgm, 0.16)], mixed)
    else:
        mixed = bgm
    run([str(FFMPEG), "-y", "-i", str(silent), "-i", str(mixed), "-c:v", "copy",
         "-c:a", "aac", "-b:a", "160k", "-shortest", "-movflags", "+faststart", str(out)])
    return out


def encode_slide_segment(kind: str, title: str, bullets: list[str], narr: str, duration_min: float, idx: int, badge: str = "") -> Path:
    img = slide_image(kind, title, bullets, badge)
    voice = WORK / f"seg_{idx:02d}_voice.wav"
    bgm = WORK / f"seg_{idx:02d}_bgm.wav"
    mix = WORK / f"seg_{idx:02d}_mix.wav"
    out = WORK / f"seg_{idx:02d}.mp4"
    speak(narr, voice)
    dur = max(duration_min, wav_duration(voice) + 0.8)
    make_bgm(dur, bgm)
    mix_audio([(voice, 1.0), (bgm, 0.18)], mix)
    encode_image_segment(img, mix, out, dur)
    return out


def encode_photo_segment(src_name: str, title: str, subtitle: str, duration: float, idx: int) -> Path:
    img = image_slide_from_photo(src_name, title, subtitle, idx)
    bgm = WORK / f"seg_{idx:02d}_bgm.wav"
    out = WORK / f"seg_{idx:02d}.mp4"
    make_bgm(duration, bgm)
    encode_image_segment(img, bgm, out, duration)
    return out


def concat(segments: list[Path], out: Path) -> None:
    lst = WORK / "concat.txt"
    lst.write_text("".join(f"file '{p.as_posix()}'\n" for p in segments), encoding="utf-8")
    tmp = out.with_suffix(".tmp.mp4")
    if tmp.exists():
        tmp.unlink()
    run([str(FFMPEG), "-y", "-f", "concat", "-safe", "0", "-i", str(lst),
         "-c", "copy", "-movflags", "+faststart", str(tmp)])
    if out.exists():
        out.unlink()
    tmp.replace(out)


def main() -> None:
    ensure()
    segs: list[Path] = []
    i = 1
    segs.append(encode_slide_segment(
        "title", "小安实验智护系统",
        ["语音实验智能体 + AIoT 安全监管底座", "面向高校基础实验：会指导、能巡检、可闭环处置"],
        "本作品名为小安实验智护系统。它不是单纯的报警器，而是把实验指导、安全监管和设备联动放在同一套样机里，让学生做实验时能得到即时帮助，老师也能看到现场风险。",
        12, i, "参赛作品演示")); i += 1
    segs.append(encode_slide_segment(
        "arch", "系统技术架构",
        ["ESP32-P4 作为中控：负责触控界面、语音调度、风险显示和 Web 后台",
         "ESP32-S3 作为传感采集端：完成预热、滤波、基线更新和执行器控制",
         "K230 作为巡检摄像头：通过 USB 把现场图像交给 P4，再由视觉大模型复核"],
        "架构上，P4 是主控台，S3 是传感和执行节点，K230 是巡检摄像头。P4 统一调度语音、屏幕、网页和手机推送；S3 先在边缘端处理传感器数据，减少误报；复杂画面由视觉大模型复核。",
        22, i, "架构")); i += 1
    segs.append(encode_slide_segment(
        "algo", "自适应基线与 D-S 融合",
        ["先学习正常实验室环境，形成温湿度、烟雾、空气质量的动态基线",
         "再看当前值相对基线的偏移，而不是固定阈值一刀切",
         "最后把多路证据合成风险等级：单一路异常先提示复核，多路一致才升级告警"],
        "算法上，系统先学习正常环境基线。后续判断风险时，不只看数值有没有超过阈值，而是看它相对本实验室正常状态偏离了多少。D S 融合把不同传感器的证据合在一起，避免一个传感器漂移就误报警。",
        24, i, "算法")); i += 1
    segs.append(encode_photo_segment("首页.jpg", "P4 中控首页", "评委先看到的是产品入口，不是开发板堆功能", 8, i)); i += 1
    segs.append(encode_video_segment("实验指导演示.mp4", 2, 92, "演示一：555 方波实验指导", "保留原声：学生提出实验目标，小安给出搭建与排查建议", i)); i += 1
    segs.append(encode_video_segment("多任务下达给小安.mp4", 0, 39, "演示二：自然语言多任务", "一次说完通风、环境播报、巡检和日报，系统拆解执行", i)); i += 1
    segs.append(encode_video_segment("小安执行任务.mp4", 0, 40, "演示三：动作闭环", "语音只控制安全辅助动作，门禁仍由身份验证和处置中心控制", i)); i += 1
    segs.append(encode_video_segment("人脸注册.mp4", 0, 15, "演示四：P4 本地人脸准入", "身份识别在端侧完成，陌生人和通行记录进入事件链", i)); i += 1
    segs.append(encode_photo_segment("风险大脑界面.jpg", "风险大脑", "展示每路证据权重、当前状态和融合后的风险等级", 12, i)); i += 1
    segs.append(encode_video_segment("实验台摆放杂乱检测.mp4", 0, 24, "演示五：K230 巡检图像复核", "不局限烟火检测，也能提示实验台摆放杂乱等现场问题", i)); i += 1
    segs.append(encode_video_segment("扫码进入web平台.mp4", 0, 31, "演示六：扫码进入 Web 后台", "手机在同一局域网查看风险、巡检图片、事件和处置入口", i)); i += 1
    segs.append(encode_photo_segment("日报手机推送.jpg", "手机推送：安全日报", "推送不是刷屏报警，而是把有价值的结论汇总给管理者", 9, i)); i += 1
    segs.append(encode_photo_segment("陌生人手机推送告警.jpg", "手机推送：陌生人告警", "异常事件单独推送，便于快速复核现场", 8, i)); i += 1
    segs.append(encode_slide_segment(
        "end", "作品总结",
        ["核心创新：把语音实验指导做成安全监管入口",
         "工程闭环：感知、推理、展示、推送和处置全部可演示",
         "后续扩展：增加更多实验知识卡片，扩展物理、化学等实验场景"],
        "总结来看，小安的不可替代点，是把安全监管嵌入实验过程。学生不是出了问题才被报警，而是在实验前、实验中和实验后都能得到指导、解释和闭环处置。",
        18, i, "总结")); i += 1
    out = OUT / "LabGuardian_demo_v2_style_cut.mp4"
    concat(segs, out)
    print(out)


if __name__ == "__main__":
    main()
