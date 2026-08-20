from __future__ import annotations

import math
import shutil
import subprocess
import textwrap
import wave
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter


ROOT = Path(r"C:\Users\1\Desktop\ESP\labguardian_p4")
MEDIA = Path(r"E:\Data\baidu\视频")
OUT = ROOT / ".contest_video"
WORK = OUT / "v3_work"
FFMPEG = Path(r"E:\Proteus 8 Professional\BIN\ffmpeg.exe")
W, H, FPS = 1280, 720, 30
FONT = Path(r"C:\Windows\Fonts\msyh.ttc")
FONT_BOLD = Path(r"C:\Windows\Fonts\msyhbd.ttc")


def run(cmd: list[str]) -> None:
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def fpath(p: Path) -> str:
    # ffmpeg filter path on Windows
    return p.as_posix().replace(":", r"\:")


def ensure() -> None:
    OUT.mkdir(exist_ok=True)
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)


def font(size: int, bold: bool = False):
    return ImageFont.truetype(str(FONT_BOLD if bold else FONT), size=size)


def center(draw: ImageDraw.ImageDraw, y: int, text: str, fnt, fill=(255, 255, 255, 255)):
    box = draw.textbbox((0, 0), text, font=fnt)
    draw.text(((W - (box[2] - box[0])) // 2, y), text, font=fnt, fill=fill)


def wrap(text: str, width: int) -> list[str]:
    return textwrap.wrap(text, width=width, break_long_words=False) or [text]


def make_bgm(duration: float = 720.0) -> Path:
    path = WORK / "bgm.wav"
    sr = 44100
    n = int(duration * sr)
    t = np.arange(n, dtype=np.float32) / sr
    audio = np.zeros(n, dtype=np.float32)
    chords = [(196.0, 246.94, 329.63), (220.0, 277.18, 369.99), (174.61, 220.0, 293.66), (164.81, 246.94, 329.63)]
    block = sr * 4
    for k in range(0, n, block):
        chord = chords[(k // block) % len(chords)]
        tt = np.arange(min(block, n - k), dtype=np.float32) / sr
        seg = sum(np.sin(2 * math.pi * f * tt) for f in chord).astype(np.float32) / len(chord)
        fade = min(6000, len(seg) // 2)
        if fade:
            seg[:fade] *= np.linspace(0, 1, fade, dtype=np.float32)
            seg[-fade:] *= np.linspace(1, 0, fade, dtype=np.float32)
        audio[k:k + len(seg)] += seg * 0.045
    pulse = (np.sin(2 * math.pi * 0.5 * t) > 0.96).astype(np.float32)
    audio += 0.012 * np.sin(2 * math.pi * 880 * t) * pulse
    pcm = (np.clip(audio, -0.2, 0.2) * 32767).astype("<i2")
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(pcm.tobytes())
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


def wav_dur(path: Path) -> float:
    with wave.open(str(path), "rb") as w:
        return w.getnframes() / float(w.getframerate())


def slide(title: str, subtitle: str, bullets: list[str], idx: int, label: str = "") -> Path:
    img = Image.new("RGB", (W, H), (6, 16, 36))
    d = ImageDraw.Draw(img, "RGBA")
    for y in range(H):
        d.line((0, y, W, y), fill=(6, 16 + y // 36, 36 + y // 14, 255))
    # tech circles
    d.ellipse((860, -250, 1460, 350), fill=(0, 145, 255, 42))
    d.ellipse((-160, 460, 360, 980), fill=(0, 211, 255, 24))
    d.rounded_rectangle((54, 44, W - 54, H - 52), radius=30, fill=(255, 255, 255, 18), outline=(90, 210, 255, 92), width=2)
    if label:
        d.rounded_rectangle((86, 74, 86 + len(label) * 24, 118), radius=15, fill=(0, 122, 255, 220))
        d.text((108, 84), label, font=font(21, True), fill=(255, 255, 255, 255))
    d.text((86, 142), title, font=font(48, True), fill=(244, 252, 255, 255))
    d.text((88, 205), subtitle, font=font(25), fill=(158, 222, 255, 255))
    d.line((88, 248, 1120, 248), fill=(0, 188, 255, 220), width=3)
    y = 292
    for i, b in enumerate(bullets, 1):
        d.rounded_rectangle((92, y - 6, 140, y + 42), radius=15, fill=(0, 116, 255, 230))
        center_box = d.textbbox((0, 0), str(i), font=font(23, True))
        d.text((116 - (center_box[2] - center_box[0]) // 2, y + 2), str(i), font=font(23, True), fill=(255, 255, 255, 255))
        lines = wrap(b, 35)
        for j, line in enumerate(lines[:2]):
            d.text((164, y + j * 34), line, font=font(28 if j == 0 else 24, j == 0), fill=(235, 248, 255, 255))
        y += 86
    path = WORK / f"slide_{idx:02d}.png"
    img.save(path, quality=95)
    return path


def photo_slide(name: str, title: str, subtitle: str, idx: int) -> Path:
    src = Image.open(MEDIA / name).convert("RGB")
    iw, ih = src.size
    scale = max(W / iw, H / ih)
    bg = src.resize((int(iw * scale), int(ih * scale)), Image.LANCZOS)
    bg = bg.crop(((bg.width - W) // 2, (bg.height - H) // 2, (bg.width + W) // 2, (bg.height + H) // 2))
    bg = Image.blend(bg.filter(ImageFilter.GaussianBlur(16)), Image.new("RGB", (W, H), (4, 12, 26)), 0.45)
    scale2 = min(1040 / iw, 480 / ih)
    fg = src.resize((int(iw * scale2), int(ih * scale2)), Image.LANCZOS)
    bg.paste(fg, ((W - fg.width) // 2, 74))
    d = ImageDraw.Draw(bg, "RGBA")
    d.rounded_rectangle((120, H - 128, W - 120, H - 50), radius=18, fill=(16, 92, 185, 225), outline=(74, 210, 255, 220), width=2)
    center(d, H - 116, title, font(31, True))
    center(d, H - 78, subtitle, font(22), (226, 245, 255, 255))
    path = WORK / f"photo_{idx:02d}.png"
    bg.save(path, quality=95)
    return path


def textfile(idx: int, suffix: str, text: str) -> Path:
    p = WORK / f"text_{idx:02d}_{suffix}.txt"
    p.write_text(text, encoding="utf-8")
    return p


def lower_filter(idx: int, title: str, sub: str) -> str:
    titlef = fpath(textfile(idx, "title", title))
    subf = fpath(textfile(idx, "sub", sub))
    fontb = fpath(FONT_BOLD)
    fontn = fpath(FONT)
    # blue lower third centered at bottom
    return (
        f"scale={W}:{H}:force_original_aspect_ratio=increase,crop={W}:{H},"
        "drawbox=x=120:y=592:w=1040:h=82:color=0x105CB9@0.86:t=fill,"
        "drawbox=x=120:y=592:w=1040:h=82:color=0x49D3FF@0.90:t=2,"
        f"drawtext=fontfile='{fontb}':textfile='{titlef}':fontsize=31:fontcolor=white:"
        "x=(w-text_w)/2:y=604,"
        f"drawtext=fontfile='{fontn}':textfile='{subf}':fontsize=22:fontcolor=0xE3F7FF:"
        "x=(w-text_w)/2:y=642,"
        "drawbox=x=34:y=30:w=410:h=48:color=0x092248@0.72:t=fill,"
        "drawbox=x=34:y=30:w=410:h=48:color=0x00BEFF@0.70:t=2,"
        f"drawtext=fontfile='{fontb}':text='小安实验智护系统 · 演示片段':fontsize=23:fontcolor=white:x=56:y=42,"
        "format=yuv420p"
    )


def image_segment(img: Path, voice_text: str | None, duration: float, idx: int, bgm: Path) -> Path:
    out = WORK / f"seg_{idx:02d}.mp4"
    if voice_text:
        voice = WORK / f"voice_{idx:02d}.wav"
        speak(voice_text, voice)
        duration = max(duration, wav_dur(voice) + 0.8)
        filt = "[1:a]volume=1.0[a0];[2:a]volume=0.16[a1];[a0][a1]amix=inputs=2:duration=first[a]"
        run([str(FFMPEG), "-y", "-loop", "1", "-t", f"{duration:.3f}", "-i", str(img),
             "-i", str(voice), "-stream_loop", "-1", "-t", f"{duration:.3f}", "-i", str(bgm),
             "-filter_complex", filt, "-map", "0:v", "-map", "[a]",
             "-vf", f"scale={W}:{H},format=yuv420p", "-r", str(FPS),
             "-c:v", "libx264", "-preset", "veryfast", "-b:v", "2200k",
             "-c:a", "aac", "-b:a", "160k", "-ac", "2", "-ar", "44100",
             "-shortest", "-movflags", "+faststart", str(out)])
    else:
        run([str(FFMPEG), "-y", "-loop", "1", "-t", f"{duration:.3f}", "-i", str(img),
             "-stream_loop", "-1", "-t", f"{duration:.3f}", "-i", str(bgm),
             "-map", "0:v", "-map", "1:a", "-vf", f"scale={W}:{H},format=yuv420p", "-r", str(FPS),
             "-c:v", "libx264", "-preset", "veryfast", "-b:v", "2200k",
             "-c:a", "aac", "-b:a", "128k", "-ac", "2", "-ar", "44100",
             "-shortest", "-movflags", "+faststart", str(out)])
    return out


def video_segment(name: str, start: float, dur: float, title: str, sub: str, idx: int, bgm: Path) -> Path:
    out = WORK / f"seg_{idx:02d}.mp4"
    vf = lower_filter(idx, title, sub)
    af = "[0:a]volume=1.05[a0];[1:a]volume=0.12[a1];[a0][a1]amix=inputs=2:duration=first[a]"
    run([str(FFMPEG), "-y", "-ss", f"{start:.3f}", "-t", f"{dur:.3f}", "-i", str(MEDIA / name),
         "-stream_loop", "-1", "-t", f"{dur:.3f}", "-i", str(bgm),
         "-filter_complex", f"[0:v]{vf}[v];{af}", "-map", "[v]", "-map", "[a]",
         "-r", str(FPS), "-c:v", "libx264", "-preset", "veryfast", "-b:v", "2300k",
         "-c:a", "aac", "-b:a", "160k", "-ac", "2", "-ar", "44100",
         "-shortest", "-movflags", "+faststart", str(out)])
    return out


def concat(segs: list[Path], out: Path) -> None:
    lst = WORK / "concat.txt"
    lst.write_text("".join(f"file '{p.as_posix()}'\n" for p in segs), encoding="utf-8")
    tmp = out.with_suffix(".tmp.mp4")
    run([str(FFMPEG), "-y", "-f", "concat", "-safe", "0", "-i", str(lst), "-c", "copy", "-movflags", "+faststart", str(tmp)])
    if out.exists():
        out.unlink()
    tmp.replace(out)


def main() -> None:
    ensure()
    bgm = make_bgm()
    segs: list[Path] = []
    i = 1
    segs.append(image_segment(slide("小安实验智护系统", "语音实验智能体 + AIoT 安全监管底座",
                                    ["面向高校基础实验教学与实验室安全管理",
                                     "核心不是单点报警，而是实验指导、现场巡检和闭环处置",
                                     "样机包含 P4 中控、S3 传感节点、K230 巡检摄像头和本地 Web 后台"], i, "参赛作品演示"),
                              "本作品名为小安实验智护系统。它把语音实验指导、安全监管和设备联动做成一套可以演示的样机，让学生做实验时能得到即时帮助，老师也能看到现场风险。", 14, i, bgm)); i += 1
    segs.append(image_segment(slide("技术架构", "P4 主控 + S3 传感执行 + K230 巡检 + 云端大模型",
                                    ["ESP32-P4 负责触控界面、语音调度、风险显示和 Web 后台",
                                     "ESP32-S3 负责传感器预热、滤波、动态基线和风扇蜂鸣器等执行",
                                     "K230 通过 USB 上传巡检图像，P4 调用视觉大模型复核复杂场景"], i, "架构说明"),
                              "架构上，P4 是主控台，S3 是传感和执行节点，K230 是巡检摄像头。P4 统一调度语音、屏幕、网页和手机推送；复杂画面由视觉大模型复核。", 16, i, bgm)); i += 1
    segs.append(image_segment(slide("算法逻辑", "自适应基线 + D-S 证据融合",
                                    ["先学习正常实验室环境，形成温湿度、烟雾和空气质量的动态基线",
                                     "再判断当前值相对基线的偏移，减少固定阈值造成的误报",
                                     "多路证据一致时升级风险，单一路异常先提示复核"], i, "算法说明"),
                              "算法上，系统先学习正常环境基线。后续判断风险时，不只看数值有没有超过阈值，而是看它相对本实验室正常状态偏离了多少。D S 融合把多路证据合在一起，避免一个传感器漂移就误报警。", 18, i, bgm)); i += 1
    segs.append(image_segment(photo_slide("首页.jpg", "P4 中控首页", "评委看到的是完整产品入口，不是开发板功能堆叠", i), None, 7, i, bgm)); i += 1
    segs.append(video_segment("实验指导演示.mp4", 0, 95, "演示一：555 方波实验指导", "保留原声：小安给出搭建步骤、参数计算和故障排查", i, bgm)); i += 1
    segs.append(video_segment("多任务下达给小安.mp4", 0, 39, "演示二：自然语言多任务", "一次说完通风、环境播报、巡检和日报，系统拆解执行", i, bgm)); i += 1
    segs.append(video_segment("小安执行任务.mp4", 0, 39, "演示三：动作闭环", "语音执行安全辅助动作，门禁仍由身份验证和处置中心控制", i, bgm)); i += 1
    segs.append(video_segment("人脸注册.mp4", 0, 15, "演示四：P4 本地人脸准入", "身份识别在端侧完成，通行和陌生人事件进入记录", i, bgm)); i += 1
    segs.append(image_segment(photo_slide("风险大脑界面.jpg", "风险大脑", "每路证据权重、当前状态和融合风险等级集中显示", i), None, 10, i, bgm)); i += 1
    segs.append(video_segment("实验台摆放杂乱检测.mp4", 0, 24, "演示五：K230 视觉巡检", "不仅看烟火，也能提示实验台摆放杂乱等现场问题", i, bgm)); i += 1
    segs.append(video_segment("扫码进入web平台.mp4", 0, 31, "演示六：扫码进入 Web 后台", "手机在同一局域网查看风险、巡检图片、事件和处置入口", i, bgm)); i += 1
    segs.append(image_segment(photo_slide("日报手机推送.jpg", "手机推送：安全日报", "把有价值的结论汇总给管理者，而不是频繁刷屏", i), None, 8, i, bgm)); i += 1
    segs.append(image_segment(photo_slide("陌生人手机推送告警.jpg", "手机推送：陌生人告警", "异常事件单独推送，便于快速复核现场", i), None, 7, i, bgm)); i += 1
    segs.append(image_segment(slide("作品总结", "听得懂实验，看得见现场，解释得清风险，能闭环处置",
                                    ["核心创新：把语音实验智能体作为安全监管入口",
                                     "工程闭环：感知、推理、展示、推送和处置全部可演示",
                                     "扩展方向：继续加入更多电子、物理、化学实验知识卡片"], i, "总结"),
                              "总结来看，小安的不可替代点，是把安全监管嵌入实验过程。学生不是出了问题才被报警，而是在实验前、实验中和实验后都能得到指导、解释和闭环处置。", 16, i, bgm)); i += 1
    concat(segs, OUT / "LabGuardian_demo_v3_style_fast.mp4")
    print(OUT / "LabGuardian_demo_v3_style_fast.mp4")


if __name__ == "__main__":
    main()
