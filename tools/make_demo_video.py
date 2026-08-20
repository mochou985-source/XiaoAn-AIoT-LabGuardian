from __future__ import annotations

import math
import os
import subprocess
import textwrap
import wave
from dataclasses import dataclass
from pathlib import Path

import cv2
import numpy as np
from PIL import Image, ImageDraw, ImageFont


ROOT = Path(r"C:\Users\1\Desktop\ESP\labguardian_p4")
MEDIA = Path("E:/Data/baidu/\u89c6\u9891")
OUT = ROOT / ".contest_video"
OUT.mkdir(exist_ok=True)

FFMPEG = Path(r"E:\Proteus 8 Professional\BIN\ffmpeg.exe")
PY_FPS = 30
W, H = 1920, 1080
FONT = Path(r"C:\Windows\Fonts\msyh.ttc")
FONT_BOLD = Path(r"C:\Windows\Fonts\msyhbd.ttc")


@dataclass
class Segment:
    kind: str
    title: str
    caption: str
    narration: str
    source: str | None = None
    start: float = 0.0
    base_duration: float = 12.0
    accent: tuple[int, int, int] = (0, 194, 214)


SEGMENTS: list[Segment] = [
    Segment(
        "card",
        "小安实验智护系统",
        "语音实验智能体 + AIoT 安全监管底座",
        "本作品面向高校基础实验教学场景，构建小安实验智护系统。它不是单纯报警器，而是把语音实验指导、现场感知、风险融合和闭环处置整合到一台可演示的实验室中控样机中。",
        base_duration=17,
        accent=(0, 194, 214),
    ),
    Segment(
        "image",
        "桌面式中控入口",
        "P4 触摸屏集中呈现：实验指导、风险大脑、巡检、处置和后台入口",
        "系统首页采用应用式中控布局。评委能直接看到五类核心能力：小安语音实验智能体、风险大脑、智能巡检、安全简报和处置中心。所有功能都围绕实验过程展开，而不是孤立展示传感器数值。",
        "首页.jpg",
        base_duration=23,
        accent=(0, 194, 214),
    ),
    Segment(
        "card",
        "系统技术架构",
        "P4 主控调度 · S3 传感器边缘预处理 · K230 视觉巡检 · 云端大模型复核",
        "技术架构分为四层。第一层是传感与执行，包括温湿度、气体、烟雾、门禁、风扇和蜂鸣器。第二层由 ESP32 S3 负责预热、滤波、基线和传感器状态上报。第三层是 ESP32 P4 中控，负责界面、语音、融合决策、人脸准入和本地网页。第四层接入豆包文本与视觉大模型，用于复杂场景解释、实验指导和日报生成。",
        base_duration=36,
        accent=(39, 209, 124),
    ),
    Segment(
        "video",
        "小安语音实验智能体",
        "以 555 方波实验为例：先理解实验目标，再给出电阻电容选择、接线与示波器验证",
        "小安的核心价值是实验指导。学生可以说，我要用五五五定时器搭建一千赫兹方波。系统会先理解目标，再给出当前最需要的三步操作，例如供电、复位脚、二六脚电容节点，以及示波器应该看到的方波频率和占空比。",
        "实验指导演示.mp4",
        start=8,
        base_duration=55,
        accent=(0, 194, 214),
    ),
    Segment(
        "video",
        "二十秒连续多任务",
        "一次语音可同时下达通风、环境查询、巡检和日报任务",
        "语音交互支持连续对话和多任务解析。用户一次说出打开排风扇、播报当前环境、开始巡检并生成日报时，系统会拆解任务：本地动作立即执行，视觉巡检和日报排队接续完成，最后合并反馈每一项的执行状态。",
        "多任务下达给小安.mp4",
        start=1,
        base_duration=39,
        accent=(255, 183, 77),
    ),
    Segment(
        "video",
        "语音动作闭环",
        "风扇、蜂鸣器等授权动作可直接联动；门禁不开放给语音通道",
        "安全边界上，语音可以控制通风、蜂鸣和查询状态，但不能直接开门。门禁操作仍保留在人脸识别页面和处置中心，避免语音误识别带来权限风险。这一点体现了智能体不是越权执行，而是可解释、可约束地协助实验。",
        "小安执行任务.mp4",
        start=0,
        base_duration=36,
        accent=(255, 183, 77),
    ),
    Segment(
        "video",
        "P4 本地人脸准入",
        "人脸识别独立页面运行，负责实验室准入和陌生人记录",
        "人员准入由 P4 本地人脸识别完成。注册和验证在设备端完成，身份结果用于门禁模拟、事件记录和手机告警。这样可以把实验指导与门禁权限分开，既便于演示，也符合实验室安全管理逻辑。",
        "人脸注册.mp4",
        start=0,
        base_duration=20,
        accent=(39, 209, 124),
    ),
    Segment(
        "image",
        "风险大脑：从阈值报警到证据融合",
        "自适应基线看趋势，D-S 融合看证据可信度，输出可解释风险指数",
        "传统系统通常是超过固定阈值就报警，容易误报。这里引入自适应基线和 D S 证据融合。自适应基线先学习实验室正常状态，判断当前温度、气体和烟雾是否偏离自己的历史水平；D S 融合再把传感器、基线偏移、视觉巡检和门禁事件作为多路证据综合起来，形成一个评委能看懂的风险指数和风险等级。",
        "风险大脑界面.jpg",
        base_duration=45,
        accent=(255, 77, 94),
    ),
    Segment(
        "card",
        "算法解释：评委能听懂的版本",
        "不是讲代码，而是回答三个问题：正常是什么？异常偏离多少？多路证据是否互相支持？",
        "自适应基线可以理解为设备给每个实验室建立自己的正常画像。白天、夜晚和不同通风条件下，传感器底噪可能不同，所以系统先学习稳定区间，再看偏移幅度。D S 融合可以理解为多名观察员投票：传感器说空气异常，视觉说实验台杂乱，门禁说陌生人出现，多路证据越一致，系统越敢提升风险等级；证据冲突时，则给出待复核而不是直接严重告警。",
        base_duration=44,
        accent=(255, 77, 94),
    ),
    Segment(
        "video",
        "K230 视觉巡检",
        "通过 USB 上传巡检图像，P4 调用视觉大模型复核复杂现场",
        "K230 作为视觉巡检节点，负责采集实验台画面并通过 USB 发送给 P4。P4 统一缓存图像、上传视觉大模型，并把结论展示到本地屏幕和网页。比如实验台摆放杂乱时，系统给出待整理提醒，而不是只做烟火检测。",
        "实验台摆放杂乱检测.mp4",
        start=0,
        base_duration=30,
        accent=(0, 194, 214),
    ),
    Segment(
        "video",
        "本地 Web 后台",
        "手机扫码进入局域网后台，查看环境、风险、巡检图像和远程处置",
        "本地网页面向手机和电脑浏览器，不依赖公网代理。扫码后可以看到风险指数、环境状态、巡检图片、事件记录和处置按钮。它适合老师在实验室内快速查看状态，也适合演示系统闭环。",
        "扫码进入web平台.mp4",
        start=2,
        base_duration=33,
        accent=(39, 209, 124),
    ),
    Segment(
        "image",
        "手机推送与安全日报",
        "高价值事件才推送：陌生人、巡检待复核、日报和关键告警",
        "手机推送遵循少打扰原则。普通通行只进入本地记录；陌生人、巡检待复核和日报会推送到手机。日报汇总当天环境、巡检、门禁、处置状态和 AI 分析，帮助老师快速判断今天实验室是否安全闭环。",
        "日报手机推送.jpg",
        base_duration=27,
        accent=(255, 183, 77),
    ),
    Segment(
        "image",
        "远程处置中心",
        "人工接管风扇、蜂鸣器和门禁模拟，形成事件确认闭环",
        "处置中心提供人工接管入口，包括打开风扇、关闭风扇、蜂鸣告警、关闭蜂鸣和门禁模拟。系统强调的是处置闭环：发现问题、解释原因、执行动作、记录证据、人工确认。",
        "手动操作界面.jpg",
        base_duration=24,
        accent=(0, 194, 214),
    ),
    Segment(
        "card",
        "作品总结",
        "听得懂实验 · 看得见现场 · 解释得清风险 · 能闭环处置",
        "最终，本作品的差异点不在于多接几个传感器，而是把安全监管嵌入实验过程。小安智能体帮助学生完成实验，P4 中控融合多源证据，K230 提供视觉巡检，网页和手机推送完成远程查看与处置。系统具备可演示、可扩展、可落地的高校实验室 AIoT 应用价值。",
        base_duration=28,
        accent=(0, 194, 214),
    ),
]


def run(cmd: list[str], **kwargs) -> None:
    subprocess.run(cmd, check=True, **kwargs)


def load_font(size: int, bold: bool = False) -> ImageFont.FreeTypeFont:
    return ImageFont.truetype(str(FONT_BOLD if bold else FONT), size)


def wrap_text(draw: ImageDraw.ImageDraw, text: str, font: ImageFont.FreeTypeFont, max_width: int) -> list[str]:
    lines: list[str] = []
    for para in text.split("\n"):
        current = ""
        for ch in para:
            trial = current + ch
            if draw.textbbox((0, 0), trial, font=font)[2] <= max_width:
                current = trial
            else:
                if current:
                    lines.append(current)
                current = ch
        if current:
            lines.append(current)
    return lines


def draw_panel(draw: ImageDraw.ImageDraw, box: tuple[int, int, int, int], fill: tuple[int, int, int, int],
               outline: tuple[int, int, int, int] | None = None, radius: int = 24) -> None:
    draw.rounded_rectangle(box, radius=radius, fill=fill, outline=outline, width=2 if outline else 1)


def make_card(seg: Segment, idx: int) -> np.ndarray:
    img = Image.new("RGB", (W, H), (4, 14, 27))
    draw = ImageDraw.Draw(img, "RGBA")
    accent = seg.accent
    for r in range(900, 80, -40):
        alpha = int(18 * (r / 900))
        draw.ellipse((-260, -260, r, r), fill=(*accent, alpha))
    draw.rectangle((0, 0, W, H), fill=(3, 10, 22, 100))
    draw_panel(draw, (70, 78, W - 70, H - 78), (10, 29, 52, 220), (*accent, 180), 34)
    small = load_font(28)
    title_font = load_font(60, True)
    sub_font = load_font(32)
    body_font = load_font(29)
    draw.text((98, 105), f"LabGuardian · 作品演示  {idx:02d}", font=small, fill=(142, 184, 220, 255))
    draw.text((98, 170), seg.title, font=title_font, fill=(245, 250, 255, 255))
    draw.line((98, 255, 1180, 255), fill=(*accent, 230), width=4)
    draw.text((98, 290), seg.caption, font=sub_font, fill=(185, 236, 255, 255))
    y = 368
    for line in wrap_text(draw, seg.narration, body_font, 1050)[:7]:
        draw.text((108, y), line, font=body_font, fill=(226, 237, 248, 255))
        y += 48
    return np.array(img)


def fit_frame(frame: np.ndarray) -> np.ndarray:
    if frame is None:
        return np.zeros((H, W, 3), dtype=np.uint8)
    if frame.ndim == 2:
        frame = cv2.cvtColor(frame, cv2.COLOR_GRAY2BGR)
    h, w = frame.shape[:2]
    scale = min(W / w, H / h)
    nw, nh = int(w * scale), int(h * scale)
    resized = cv2.resize(frame, (nw, nh), interpolation=cv2.INTER_AREA)
    canvas = np.zeros((H, W, 3), dtype=np.uint8)
    canvas[:] = (8, 16, 28)
    x, y = (W - nw) // 2, (H - nh) // 2
    canvas[y:y + nh, x:x + nw] = resized
    return canvas


def overlay(frame_rgb: np.ndarray, seg: Segment, idx: int, t: float, dur: float) -> np.ndarray:
    img = Image.fromarray(frame_rgb)
    draw = ImageDraw.Draw(img, "RGBA")
    accent = seg.accent
    title_font = load_font(30, True)
    cap_font = load_font(27)
    small_font = load_font(22)

    draw_panel(draw, (36, 32, W - 36, 104), (5, 17, 32, 185), (*accent, 190), 20)
    draw.text((62, 50), seg.title, font=title_font, fill=(250, 253, 255, 255))
    draw.text((W - 185, 55), f"{idx:02d}/{len(SEGMENTS):02d}", font=small_font, fill=(150, 190, 220, 255))
    bar_w = int((W - 120) * min(max(t / max(dur, 0.1), 0), 1))
    draw.rounded_rectangle((60, 96, 60 + bar_w, 101), radius=3, fill=(*accent, 230))

    lines = wrap_text(draw, seg.caption, cap_font, W - 190)[:2]
    cap_h = 64 + 34 * (len(lines) - 1)
    y0 = H - cap_h - 34
    draw_panel(draw, (58, y0, W - 58, H - 34), (4, 12, 24, 205), (*accent, 150), 18)
    y = y0 + 18
    for line in lines:
        draw.text((88, y), line, font=cap_font, fill=(235, 247, 255, 255))
        y += 34
    return np.array(img)


def create_tts_wav(text: str, out_wav: Path) -> None:
    txt = out_wav.with_suffix(".txt")
    txt.write_text(text, encoding="utf-8")
    ps = f"""
Add-Type -AssemblyName System.Speech
$s = New-Object System.Speech.Synthesis.SpeechSynthesizer
$s.SelectVoice('Microsoft Huihui Desktop')
$s.Rate = 0
$s.Volume = 100
$text = Get-Content -Path '{txt}' -Raw -Encoding UTF8
$s.SetOutputToWaveFile('{out_wav}')
$s.Speak($text)
$s.Dispose()
"""
    run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", ps])


def wav_duration(path: Path) -> float:
    with wave.open(str(path), "rb") as wv:
        return wv.getnframes() / float(wv.getframerate())


def read_wav_pcm(path: Path) -> tuple[bytes, int, int, int]:
    with wave.open(str(path), "rb") as wv:
        params = (wv.getnchannels(), wv.getsampwidth(), wv.getframerate())
        return wv.readframes(wv.getnframes()), *params


def combine_audio(wavs: list[Path], durations: list[float], out_wav: Path) -> None:
    pcm_parts: list[bytes] = []
    channels = width = rate = None
    for wav_path, dur in zip(wavs, durations):
        pcm, ch, sw, sr = read_wav_pcm(wav_path)
        if channels is None:
            channels, width, rate = ch, sw, sr
        assert (ch, sw, sr) == (channels, width, rate)
        target_frames = int(round(dur * sr))
        current_frames = len(pcm) // (ch * sw)
        pcm_parts.append(pcm)
        if current_frames < target_frames:
            pcm_parts.append(b"\x00" * ((target_frames - current_frames) * ch * sw))
    with wave.open(str(out_wav), "wb") as out:
        out.setnchannels(channels or 1)
        out.setsampwidth(width or 2)
        out.setframerate(rate or 16000)
        for p in pcm_parts:
            out.writeframes(p)


def make_image_frame(path: Path) -> np.ndarray:
    im = Image.open(path).convert("RGB")
    frame = cv2.cvtColor(np.array(im), cv2.COLOR_RGB2BGR)
    return fit_frame(frame)[:, :, ::-1]


def render_video(durations: list[float], out_wav: Path, out_mp4: Path) -> None:
    tmp_mp4 = out_mp4.with_suffix(".tmp.mp4")
    if tmp_mp4.exists():
        tmp_mp4.unlink()
    cmd = [
        str(FFMPEG), "-y",
        "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{W}x{H}", "-r", str(PY_FPS), "-i", "-",
        "-i", str(out_wav),
        "-c:v", "libx264", "-preset", "veryfast",
        "-b:v", "3600k", "-maxrate", "4500k", "-bufsize", "9000k",
        "-pix_fmt", "yuv420p",
        "-c:a", "aac", "-b:a", "160k",
        "-shortest", "-movflags", "+faststart",
        str(tmp_mp4),
    ]
    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    assert proc.stdin is not None
    for idx, (seg, dur) in enumerate(zip(SEGMENTS, durations), start=1):
        total = max(1, int(round(dur * PY_FPS)))
        cap = None
        still = None
        if seg.kind == "video" and seg.source:
            cap = cv2.VideoCapture(str(MEDIA / seg.source))
            src_fps = cap.get(cv2.CAP_PROP_FPS) or 30.0
            cap.set(cv2.CAP_PROP_POS_FRAMES, int(seg.start * src_fps))
        elif seg.kind == "image" and seg.source:
            still = make_image_frame(MEDIA / seg.source)
        else:
            still = make_card(seg, idx)

        last_frame = still
        for f in range(total):
            t = f / PY_FPS
            if cap is not None:
                ok, bgr = cap.read()
                if ok:
                    last_frame = fit_frame(bgr)[:, :, ::-1]
                frame = last_frame
            else:
                frame = still
            frame = overlay(frame, seg, idx, t, dur)
            proc.stdin.write(frame.astype(np.uint8).tobytes())
        if cap is not None:
            cap.release()
    proc.stdin.close()
    ret = proc.wait()
    if ret != 0:
        raise RuntimeError(f"ffmpeg failed: {ret}")
    if out_mp4.exists():
        out_mp4.unlink()
    tmp_mp4.replace(out_mp4)


def main() -> None:
    wavs: list[Path] = []
    durations: list[float] = []
    for i, seg in enumerate(SEGMENTS, start=1):
        wav = OUT / f"narr_{i:02d}.wav"
        if not wav.exists():
            create_tts_wav(seg.narration, wav)
        audio_dur = wav_duration(wav)
        durations.append(max(seg.base_duration, audio_dur + 0.8))
        wavs.append(wav)
        print(f"{i:02d} {seg.title}: audio={audio_dur:.1f}s clip={durations[-1]:.1f}s")

    total = sum(durations)
    print(f"total={total:.1f}s")
    audio = OUT / "narration_combined.wav"
    combine_audio(wavs, durations, audio)
    out_mp4 = OUT / "LabGuardian_demo_draft_v1.mp4"
    render_video(durations, audio, out_mp4)
    print(out_mp4)


if __name__ == "__main__":
    main()
