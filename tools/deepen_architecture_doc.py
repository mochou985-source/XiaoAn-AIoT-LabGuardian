from __future__ import annotations

from pathlib import Path

import docx
from docx.enum.table import WD_CELL_VERTICAL_ALIGNMENT, WD_TABLE_ALIGNMENT
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Inches, Pt, RGBColor


DOC = Path(r"C:\Users\1\Desktop\物联网竞赛\小安AIoT实验智护系统_设计文档_详尽版.docx")


def set_run_font(run, size=10.5, bold=None, color=None):
    run.font.name = "宋体"
    run._element.rPr.rFonts.set(qn("w:eastAsia"), "宋体")
    run._element.rPr.rFonts.set(qn("w:ascii"), "Times New Roman")
    run._element.rPr.rFonts.set(qn("w:hAnsi"), "Times New Roman")
    run.font.size = Pt(size)
    if bold is not None:
        run.bold = bold
    if color:
        run.font.color.rgb = RGBColor.from_string(color)


def para_style(p, first=True):
    p.paragraph_format.space_after = Pt(5)
    p.paragraph_format.line_spacing = 1.25
    if first:
        p.paragraph_format.first_line_indent = Pt(21)
    for r in p.runs:
        set_run_font(r)


def insert_p_after(paragraph, text, style=None, first=True):
    new = OxmlElement("w:p")
    paragraph._p.addnext(new)
    p = docx.text.paragraph.Paragraph(new, paragraph._parent)
    if style:
        p.style = style
    r = p.add_run(text)
    set_run_font(r, 10.5)
    para_style(p, first)
    return p


def insert_h_after(paragraph, text, level=3):
    p = insert_p_after(paragraph, text, style=f"Heading {level}", first=False)
    for r in p.runs:
        set_run_font(r, 12 if level == 3 else 13, True, "1F4E79")
    p.paragraph_format.space_before = Pt(8)
    p.paragraph_format.space_after = Pt(4)
    return p


def find_para(doc, exact):
    for p in doc.paragraphs:
        if p.text.strip() == exact:
            return p
    raise RuntimeError(f"missing paragraph: {exact}")


def shade(cell, fill):
    pr = cell._tc.get_or_add_tcPr()
    shd = pr.find(qn("w:shd"))
    if shd is None:
        shd = OxmlElement("w:shd")
        pr.append(shd)
    shd.set(qn("w:fill"), fill)


def cell_text(cell, text, header=False):
    cell.text = ""
    p = cell.paragraphs[0]
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER if header else WD_ALIGN_PARAGRAPH.LEFT
    r = p.add_run(text)
    set_run_font(r, 9.2 if not header else 9.5, header, "FFFFFF" if header else None)
    p.paragraph_format.line_spacing = 1.15
    p.paragraph_format.space_after = Pt(0)
    cell.vertical_alignment = WD_CELL_VERTICAL_ALIGNMENT.CENTER
    if header:
        shade(cell, "1F4E79")


def table_after(doc, paragraph, rows, widths):
    t = doc.add_table(rows=len(rows), cols=len(rows[0]))
    t.style = "Table Grid"
    t.alignment = WD_TABLE_ALIGNMENT.CENTER
    t.autofit = False
    for ri, row in enumerate(rows):
        for ci, text in enumerate(row):
            cell_text(t.cell(ri, ci), text, ri == 0)
            t.cell(ri, ci).width = Inches(widths[ci])
    tbl = t._tbl
    t._element.getparent().remove(t._element)
    paragraph._p.addnext(tbl)
    return t


def main():
    doc = docx.Document(DOC)

    anchor = find_para(doc, "总体架构")
    cursor = anchor
    cursor = insert_h_after(cursor, "架构设计主线", 3)
    cursor = insert_p_after(cursor,
        "本系统的技术架构可以用一句话概括：P4负责中控闭环，S3负责可信传感，K230负责现场取证，云端模型负责复杂语义理解。这样设计不是简单堆硬件，而是把不同处理器放到最适合的位置：实时性强、需要稳定显示和处置的任务放在P4本地；连续采样、预热、滤波和基线学习放在S3；图像采集和安装视角独立出来放在K230；需要自然语言理解和复杂画面判断的任务交给云端模型。")
    cursor = insert_p_after(cursor,
        "这种主线能解决三个工程问题。第一，P4始终是主控，评委看到的屏幕、Web、推送和日报都由P4统一输出，不会出现多个板子各自为政。第二，传感器和视觉节点不会直接越权执行动作，只向P4提供证据，避免系统安全边界混乱。第三，云端模型只增强理解能力，不承担底层保护职责；网络异常时，P4仍然能显示状态、执行硬规则、控制风扇/蜂鸣器/舵机并保存事件。")

    cursor = insert_h_after(cursor, "端到端数据流", 3)
    cursor = insert_p_after(cursor,
        "系统运行时的数据流分为语音流、环境流、视觉流和处置流四条主链路。语音流从“你好小安”本地唤醒开始，经过录音、ASR、术语纠错、知识卡片检索、豆包聊天模型推理，再输出屏幕摘要和SYN6988语音播报。环境流从S3采集端开始，先完成预热过滤、滑动滤波、基线学习和异常评分，再以JSON方式发给P4。视觉流由K230按定时或P4请求采集JPEG证据帧，P4缓存到Web并按需提交视觉模型。处置流由P4统一下发，执行器动作后再回到P4刷新页面、Web和日报。")
    table_after(doc, cursor, [
        ["链路", "起点", "P4处理", "终点", "为什么这样设计"],
        ["语音实验指导链路", "WakeNet唤醒与麦克风录音", "ASR文本纠错、工具意图解析、知识卡片增强、LLM请求调度", "屏幕摘要、TTS播报、可选工具动作", "把双手操作场景下最常用的人机交互做成核心能力"],
        ["环境安全链路", "S3传感器采样", "只接收可信值、质量标志和风险分量，参与融合与展示", "风险大脑、Web、日报", "原始数据在传感端清洗，P4不重复处理采样细节"],
        ["视觉巡检链路", "K230巡检图像", "USB接收JPEG、缓存Web、提交视觉模型、解析结构化结果", "巡检页、Web图片、手机推送、日报证据", "不用实时视频流，改用稳定证据帧，更适合比赛演示和闭环记录"],
        ["身份准入链路", "P4本地摄像头", "ESP-WHO/ESP-DL本地检测识别、用户库管理、门禁模拟状态刷新", "人脸页、门禁事件、日报", "身份数据不上传云端，突出端侧隐私保护"],
        ["处置闭环链路", "屏幕按钮、规则联动或智能体工具意图", "权限检查、串口命令、状态快照、事件记录", "小风扇、蜂鸣器、SG90舵机、Web/推送", "动作必须可追踪，避免只有控制没有反馈"],
    ], [1.1, 1.35, 2.35, 1.6, 2.0])

    cursor = insert_h_after(cursor, "P4内部任务与资源隔离", 3)
    cursor = insert_p_after(cursor,
        "P4同时承担显示、人脸识别、音频、USB图像、Wi-Fi和HTTPS请求，资源冲突是样机稳定性的关键风险。工程实现上把高实时性任务和高内存任务隔离：UI刷新和人脸预览保持固定节拍；WakeNet监听和录音在音频任务中连续运行；ASR、聊天模型、视觉模型、日报生成属于高内存网络任务，通过统一的网络占用标志串行执行；K230巡检在语音或日报繁忙时延后，避免多个TLS请求和图像缓冲同时占用SRAM。")
    cursor = insert_p_after(cursor,
        "人脸识别使用P4摄像头和本地模型，预览帧通过PPA完成旋转、缩放和镜像等图像处理，降低CPU搬运压力。识别计算不追求每帧都比对，而是预览持续刷新、检测框实时跟随、特征比对按节拍进行；这样比“每帧识别”更适合P4这种多任务中控，因为比赛演示更需要画面流畅、状态可信和授权结果稳定。")
    table_after(doc, cursor, [
        ["任务", "实时性要求", "主要资源", "隔离策略", "异常时降级"],
        ["LVGL界面", "高", "LCD、PSRAM、UI对象", "只消费状态快照，不直接阻塞等网络返回", "显示上一次可信状态"],
        ["人脸识别", "高", "MIPI-CSI、PPA、模型、PSRAM", "预览与识别节拍分离，语音云任务后恢复相机资源", "只显示未检测/待验证，不误开门"],
        ["语音链路", "中高", "I2S、WakeNet模型、PCM缓冲、ASR HTTPS", "录音期间暂停唤醒，ASR期间串行占用网络AI", "ASR失败则提示重说，按钮功能仍可用"],
        ["K230巡检", "中", "USB、JPEG缓冲、视觉模型HTTPS", "按需取证，网络繁忙时排队或提示稍后巡检", "Web保留最近一帧或显示待复核"],
        ["Web/推送/日报", "中", "Wi-Fi、HTTP服务、TLS缓冲、SD卡", "云任务期间暂停非关键后台连接，结束后恢复", "本地保存日报或事件，网络恢复后可补发"],
    ], [1.25, 1.05, 1.6, 2.2, 2.05])

    cursor = insert_h_after(cursor, "端云协同与模型调用架构", 3)
    cursor = insert_p_after(cursor,
        "端云协同不是把所有判断都交给大模型，而是遵循“端侧先保证安全，云端再提升理解”的原则。P4本地负责唤醒、按钮、状态机、硬规则、基线融合和执行器动作；云端负责两类端侧难以完成的任务：一是把学生自然语言转化为实验指导和工具意图，二是理解K230图像中的复杂语义，如桌面杂乱、仪器摆放、光线不足和疑似危险动作。")
    cursor = insert_p_after(cursor,
        "聊天模型调用时，P4会把ASR文本、当前实验上下文、环境状态、可调用工具和知识卡片摘要一起写入提示词，要求模型输出“可播报回答 + 工具意图 + 屏幕摘要”。视觉模型调用时，P4把JPEG转为base64并配套电子实验室巡检提示词，要求返回风险等级、置信度、发现项、原因和建议动作。模型输出进入P4解析层后才会影响UI、推送或日报，避免大模型自由文本直接控制硬件。")

    cursor = insert_h_after(cursor, "为什么不是普通物联网监控系统", 3)
    cursor = insert_p_after(cursor,
        "普通物联网监控作品通常沿着“传感器采集—阈值报警—手机显示”的路线展开，创新点容易停留在多传感器数量和页面展示。本作品的核心差异是把实验过程本身纳入系统：学生先通过语音说明要做什么实验，小安再结合知识卡片和现场状态给出指导；安全监管不是独立弹窗，而是在实验指导、巡检、风险解释、处置和日报中持续发挥作用。")
    cursor = insert_p_after(cursor,
        "因此文档和演示应重点强调三个“闭环”：实验指导闭环，从任务理解到参数建议再到连续追问；安全证据闭环，从S3环境、K230图像、P4人脸和执行器状态到D-S融合解释；管理记录闭环，从风险升级到处置动作、手机推送、Web查看和安全日报。评委需要看到系统不只是会报警，而是能辅助学生把实验做对、把风险说清、把处置留痕。")

    doc.save(DOC)
    print(DOC)


if __name__ == "__main__":
    main()
