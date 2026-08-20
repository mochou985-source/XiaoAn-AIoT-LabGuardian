"""Build the final landscape contest-video draft from the editable PPT frames and real demos.

The voiceover is deliberately confined to the briefing pages.  Real demo segments retain
their original audio so the film feels like an engineering demonstration, not a synthetic ad.
"""
from __future__ import annotations

import asyncio
import os
import re
import shutil
import subprocess
import sys
import time
import wave
from pathlib import Path

import numpy as np

ROOT = Path(r"C:\Users\1\Desktop\ESP\labguardian_p4")
MEDIA = Path(r"E:\Data\baidu\视频")
OUT = ROOT / ".contest_video"
FRAMES = OUT / "enhanced_ppt_preview"
WORK = OUT / "v4_work"
FFMPEG = Path(r"E:\Proteus 8 Professional\BIN\ffmpeg.exe")
PY_SITE = ROOT / ".video_tools" / "site-packages"
KOKORO_DIR = ROOT / ".video_tools" / "kokoro"

W, H, FPS = 1920, 1080, 30
# Constant 2.6 Mbps video keeps the 9-minute 1080p export below 200 MB while
# using substantially more detail than the first variable-bitrate draft.
VIDEO_RATE = "2600k"


def run(cmd: list[str]) -> None:
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def ffpath(path: Path) -> str:
    return path.as_posix().replace(":", r"\:")


def clean() -> None:
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)


def ordered_frames() -> list[Path]:
    def number(p: Path) -> int:
        match = re.search(r"(\d+)", p.stem)
        return int(match.group(1)) if match else 999
    files = sorted(FRAMES.glob("*.PNG"), key=number)
    if len(files) < 10:
        raise RuntimeError(f"PPT frames not found: {FRAMES}")
    return files


def make_bgm(duration: float = 600.0) -> Path:
    """Soft original instrumental bed; no third-party music license risk."""
    path = WORK / "soft_bgm.wav"
    # Keeping this in ffmpeg avoids loading NumPy, which can fail on a low-pagefile Windows session.
    run([
        str(FFMPEG), "-y",
        "-f", "lavfi", "-i", f"sine=frequency=196:sample_rate=44100:duration={duration}",
        "-f", "lavfi", "-i", f"sine=frequency=246.94:sample_rate=44100:duration={duration}",
        "-f", "lavfi", "-i", f"sine=frequency=293.66:sample_rate=44100:duration={duration}",
        "-filter_complex", "[0:a]volume=0.014[a];[1:a]volume=0.011[b];[2:a]volume=0.009[c];[a][b][c]amix=inputs=3,afade=t=in:st=0:d=2,afade=t=out:st=610:d=8[m]",
        "-map", "[m]", "-c:a", "pcm_s16le", "-ac", "1", "-ar", "44100", str(path)
    ])
    return path


def narrate(text: str, index: int) -> Path:
    """Generate briefing narration with the verified online Mandarin male voice only."""
    sys.path.insert(0, str(PY_SITE))
    import edge_tts

    target = WORK / f"narr_{index:02d}.mp3"
    async def speak() -> None:
        await edge_tts.Communicate(text, voice="zh-CN-YunxiNeural", rate="-3%").save(str(target))

    # School/mobile networks occasionally refuse Edge's WebSocket handshake.
    # Keep retrying the same male voice instead of silently switching speakers.
    for attempt in range(60):
        try:
            if target.exists():
                target.unlink()
            asyncio.run(speak())
            if target.exists() and target.stat().st_size > 2048:
                return target
        except Exception as exc:
            print(f"Male voice attempt {attempt + 1}/60 failed: {type(exc).__name__}")
            if attempt < 59:
                time.sleep(10)
    raise RuntimeError("Online male narration remained unavailable after 60 retries; refusing to fall back to a female voice.")


def probe_seconds(path: Path) -> float:
    result = subprocess.run(
        [str(FFMPEG), "-hide_banner", "-i", str(path)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8", errors="ignore"
    )
    match = re.search(r"Duration: (\d+):(\d+):(\d+(?:\.\d+)?)", result.stderr)
    if not match:
        raise RuntimeError(f"Cannot read duration from {path}")
    return int(match.group(1)) * 3600 + int(match.group(2)) * 60 + float(match.group(3))


def image_segment(image: Path, narration: str, index: int, bgm: Path, min_seconds: float = 0.0) -> Path:
    voice = narrate(narration, index)
    duration = max(probe_seconds(voice) + 1.2, min_seconds)
    out = WORK / f"segment_{index:02d}.mp4"
    run([
        str(FFMPEG), "-y", "-loop", "1", "-t", f"{duration:.3f}", "-i", str(image),
        "-i", str(voice), "-stream_loop", "-1", "-t", f"{duration:.3f}", "-i", str(bgm),
        "-filter_complex", "[1:a]volume=1.0[v];[2:a]volume=0.11[m];[v][m]amix=inputs=2:duration=first:dropout_transition=1[a]",
        "-map", "0:v", "-map", "[a]", "-vf", f"scale={W}:{H},format=yuv420p", "-r", str(FPS),
        "-c:v", "libx264", "-preset", "medium", "-b:v", VIDEO_RATE, "-minrate", VIDEO_RATE, "-maxrate", VIDEO_RATE, "-bufsize", "5200k",
        "-c:a", "aac", "-b:a", "128k", "-ac", "2", "-ar", "44100", "-shortest", "-movflags", "+faststart", str(out)
    ])
    return out


def lower_third(index: int, title: str, subtitle: str) -> str:
    title_file = WORK / f"lower_{index:02d}_title.txt"
    sub_file = WORK / f"lower_{index:02d}_sub.txt"
    title_file.write_text(title, encoding="utf-8")
    sub_file.write_text(subtitle, encoding="utf-8")
    font = ffpath(Path(r"C:\Windows\Fonts\msyh.ttc"))
    font_bold = ffpath(Path(r"C:\Windows\Fonts\msyhbd.ttc"))
    tf, sf = ffpath(title_file), ffpath(sub_file)
    # Only show the lower-third during the opening seconds: it identifies the scene without covering the demo.
    enable = "enable='between(t,0,9)'"
    return (
        f"scale={W}:{H}:force_original_aspect_ratio=increase,crop={W}:{H},"
        f"drawbox=x=255:y=865:w=1410:h=122:color=0x0B4F91@0.88:t=fill:{enable},"
        f"drawbox=x=255:y=865:w=1410:h=122:color=0x49C5FF@0.90:t=3:{enable},"
        f"drawtext=fontfile='{font_bold}':textfile='{tf}':fontsize=43:fontcolor=white:x=(w-text_w)/2:y=884:{enable},"
        f"drawtext=fontfile='{font}':textfile='{sf}':fontsize=28:fontcolor=0xE4F7FF:x=(w-text_w)/2:y=940:{enable},"
        "format=yuv420p"
    )


def demo_segment(name: str, seconds: float, title: str, sub: str, index: int, bgm: Path, start: float = 0.0) -> Path:
    out = WORK / f"segment_{index:02d}.mp4"
    vf = lower_third(index, title, sub)
    run([
        str(FFMPEG), "-y", "-ss", f"{start:.3f}", "-t", f"{seconds:.3f}", "-i", str(MEDIA / name),
        "-stream_loop", "-1", "-t", f"{seconds:.3f}", "-i", str(bgm),
        "-filter_complex", f"[0:v]{vf}[v];[0:a]volume=1.07[orig];[1:a]volume=0.055[music];[orig][music]amix=inputs=2:duration=first:dropout_transition=1[a]",
        "-map", "[v]", "-map", "[a]", "-r", str(FPS),
        # Camera/demo footage benefits from quality-targeted encoding more than a fixed bitrate.
        "-c:v", "libx264", "-preset", "medium", "-crf", "22", "-maxrate", "4500k", "-bufsize", "9000k",
        "-c:a", "aac", "-b:a", "128k", "-ac", "2", "-ar", "44100", "-shortest", "-movflags", "+faststart", str(out)
    ])
    return out


def concat(segments: list[Path], output: Path) -> None:
    manifest = WORK / "concat.txt"
    manifest.write_text("".join(f"file '{p.as_posix()}'\n" for p in segments), encoding="utf-8")
    temp = output.with_suffix(".temp.mp4")
    if temp.exists():
        temp.unlink()
    run([str(FFMPEG), "-y", "-f", "concat", "-safe", "0", "-i", str(manifest), "-c", "copy", "-movflags", "+faststart", str(temp)])
    if output.exists():
        output.unlink()
    temp.replace(output)


def main() -> None:
    clean()
    frames = ordered_frames()
    bgm = make_bgm(620)
    segs: list[Path] = []
    i = 1
    slides = {
        1: "本作品面向高校基础实验教学与实验室安全管理。它不是把几种传感器和几项控制功能简单堆在一起，而是围绕实验全过程，构建了小安语音实验智能体和 AIoT 安全监管底座。下面先说明系统如何工作，再进入真实样机演示。",
        2: "系统把实验交互、安全感知和视觉巡检放在一条链路上。学生以自然语言描述实验目标，小安提供连续指导；S3 节点提供可信的环境证据；P4 统一调度显示、语音、网络和事件处置；K230 只负责现场巡检视觉。这样，安全能力服务于实验，而不是独立存在。",
        3: "在硬件分工上，P4 是交互与决策中控，负责触控界面、语音任务、风险融合、P4 摄像头的人脸准入，以及局域网 Web 服务。S3 端负责传感器预热、滤波、基线和执行器控制。K230 通过 USB CDC 上传压缩巡检图像，P4 缓存后再给 Web 页面和视觉模型使用。",
        4: "传统阈值报警容易受到传感器开机波动、空气流动和实验室个体差异影响。为此，S3 先屏蔽预热阶段的无效数据，再通过平滑处理抑制瞬态噪声。在环境稳定时，基线缓慢跟随正常变化；风险判断关注当前值相对本实验室基线的偏离，因此更适合长期运行。",
        5: "多源信息不会被简单平均。每一路环境偏离、门磁状态或视觉结果先形成带可信度的独立证据。D-S 证据融合会看这些证据是否相互支持：多项一致时提升风险；如果相互冲突，就保留不确定并提示复核。也就是说，单个传感器漂移不会直接触发强报警，多个证据相互印证才会提高处置等级。",
        6: "小安的核心不是机械地执行口令，而是面向基础实验的连续交互。唤醒后，学生可一次性说明实验目标和多个需求。系统能够围绕五五五定时器方波、RC 滤波、信号发生器等场景，给出模块搭建、参数计算、仪器设置和故障排查建议。通风、巡检、播报、日报等低风险辅助任务可以由语音发起；门禁准入始终保持在人脸识别与处置中心的安全边界内。",
        7: "身份准入完全由 P4 自己的 MIPI 摄像头完成，与 K230 巡检摄像头严格分工。P4 在独立页面进行实时预览、人脸检测和本地特征比对，结果清晰区分已授权、陌生人和未检测到人脸。授权通行、陌生人告警和自动回锁都会写入事件记录，以便后续在手机和 Web 页面追溯。",
        8: "K230 作为独立巡检视觉节点，保持本地屏幕预览，同时通过 USB 向 P4 上报压缩图像。P4 缓存最新帧，使 Web 后台和视觉复核访问同一份图像证据。巡检既能定时运行，也能由用户触发；面对实验台摆放杂乱等复杂画面，P4 再请求视觉大模型给出可理解的文字结论，而不是仅显示一张图片。",
        9: "下面进入真实样机片段。每段先对应前面的能力说明，再保留现场原声展示实际交互和执行过程。",
        10: "小安实验智护系统的目标，是让学生在实验前、实验中和实验后都得到帮助：听得懂实验目标，看得见现场状态，解释得清风险依据，并让处置和记录形成闭环。后续可继续扩展更多电子、物理和化学实验知识卡片，以及多房间感知节点。",
    }
    # Use the user's revised PPT as the backbone, immediately followed by the matching real demonstration.
    for slide_no in [1, 2, 3, 4, 5, 6]:
        segs.append(image_segment(frames[slide_no - 1], slides[slide_no], i, bgm)); i += 1
    voice_detail = (
        "语音链路分为端侧唤醒、云端理解与本地播报三层。ES8311 通过 I2S 采音，WakeNet 在端侧识别你好小安，"
        "VAD 根据停顿自动结束录音。完整语句以十六千赫兹单声道 PCM 发送到百度短语音识别，OAuth 令牌按二十四小时缓存。"
        "识别文本交给豆包 seed 一点六智能体，它结合实验知识卡片、当前上下文和工具调用编排任务。最后，SYN6988 在本地播报，"
        "并对 TTL、PWM、LED 等术语作读音修正。视觉巡检使用豆包一点五视觉专业版，且所有云端任务都有图像证据时效和内存守护。"
    )
    segs.append(image_segment(frames[6], voice_detail, i, bgm)); i += 1
    segs.append(demo_segment("实验指导演示.mp4", 95, "演示一：555 方波实验指导", "保留现场原声：参数计算、搭建建议与连续追问", i, bgm)); i += 1
    segs.append(demo_segment("多任务下达给小安.mp4", 39, "演示二：自然语言多任务", "一次表达通风、播报、巡检与日报需求，系统拆解执行", i, bgm)); i += 1
    segs.append(demo_segment("小安执行任务.mp4", 39, "演示三：任务执行与状态反馈", "语音启动低风险辅助任务；门禁准入仍保留独立安全边界", i, bgm)); i += 1
    segs.append(image_segment(frames[7], slides[7], i, bgm)); i += 1
    segs.append(demo_segment("人脸注册.mp4", 15, "演示四：P4 本地人脸准入", "注册、识别、授权通行与自动回锁均在 P4 本地闭环", i, bgm)); i += 1
    segs.append(image_segment(frames[8], slides[8], i, bgm)); i += 1
    segs.append(demo_segment("实验台摆放杂乱检测.mp4", 24, "演示五：K230 现场巡检", "巡检图像经 USB 送入 P4，复杂画面由视觉模型复核", i, bgm)); i += 1
    segs.append(image_segment(frames[9], slides[9], i, bgm)); i += 1
    segs.append(demo_segment("扫码进入web平台.mp4", 31, "演示六：扫码进入局域网 Web", "查看风险状态、巡检图像、事件和可执行的处置入口", i, bgm)); i += 1
    segs.append(image_segment(frames[10], slides[10], i, bgm)); i += 1
    # The pure phone-push evidence page is followed by the final whole-system summary.
    segs.append(image_segment(frames[11], slides[10], i, bgm, min_seconds=10.0)); i += 1
    output = OUT / "小安实验智护系统_正式演示_v6_男声原声_交错演示_1080p.mp4"
    concat(segs, output)
    print(output)


if __name__ == "__main__":
    main()
