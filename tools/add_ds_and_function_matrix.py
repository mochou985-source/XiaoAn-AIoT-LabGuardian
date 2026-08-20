from __future__ import annotations

from pathlib import Path

import docx
from docx.enum.table import WD_CELL_VERTICAL_ALIGNMENT, WD_TABLE_ALIGNMENT
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Inches, Pt, RGBColor


DOC = Path(r"C:\Users\1\Desktop\物联网竞赛\小安AIoT实验智护系统_设计文档_详尽版.docx")


def set_font(run, size=10.5, bold=None, color=None):
    run.font.name = "宋体"
    run._element.rPr.rFonts.set(qn("w:eastAsia"), "宋体")
    run._element.rPr.rFonts.set(qn("w:ascii"), "Times New Roman")
    run._element.rPr.rFonts.set(qn("w:hAnsi"), "Times New Roman")
    run.font.size = Pt(size)
    if bold is not None:
        run.bold = bold
    if color:
        run.font.color.rgb = RGBColor.from_string(color)


def style_p(p, first=True):
    p.paragraph_format.line_spacing = 1.25
    p.paragraph_format.space_after = Pt(5)
    if first:
        p.paragraph_format.first_line_indent = Pt(21)
    for r in p.runs:
        set_font(r)


def insert_p_after(paragraph, text, style=None, first=True):
    new = OxmlElement("w:p")
    paragraph._p.addnext(new)
    p = docx.text.paragraph.Paragraph(new, paragraph._parent)
    if style:
        p.style = style
    r = p.add_run(text)
    set_font(r)
    style_p(p, first)
    return p


def insert_h_after(paragraph, text, level=3):
    p = insert_p_after(paragraph, text, style=f"Heading {level}", first=False)
    for r in p.runs:
        set_font(r, 12, True, "1F4E79")
    p.paragraph_format.space_before = Pt(8)
    p.paragraph_format.space_after = Pt(4)
    return p


def find_para(doc, exact):
    for p in doc.paragraphs:
        if p.text.strip() == exact:
            return p
    raise RuntimeError(exact)


def shade(cell, fill):
    pr = cell._tc.get_or_add_tcPr()
    shd = pr.find(qn("w:shd"))
    if shd is None:
        shd = OxmlElement("w:shd")
        pr.append(shd)
    shd.set(qn("w:fill"), fill)


def set_cell(cell, text, header=False):
    cell.text = ""
    p = cell.paragraphs[0]
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER if header else WD_ALIGN_PARAGRAPH.LEFT
    r = p.add_run(text)
    set_font(r, 8.8 if not header else 9.2, header, "FFFFFF" if header else None)
    p.paragraph_format.line_spacing = 1.12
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
            set_cell(t.cell(ri, ci), text, ri == 0)
            t.cell(ri, ci).width = Inches(widths[ci])
    tbl = t._tbl
    t._element.getparent().remove(t._element)
    paragraph._p.addnext(tbl)
    return t


def main():
    doc = docx.Document(DOC)

    # Add a function implementation matrix under 功能设计.
    anchor = find_para(doc, "系统功能围绕“实验指导辅助、安全监管支撑、后台记录闭环”设计。屏幕首页保留风险概览和常用入口，各功能页按应用式布局呈现。")
    h = insert_h_after(anchor, "主要功能实现路径", 3)
    p = insert_p_after(h,
        "为避免文档停留在功能清单层面，表3-1给出每个主要功能的工程实现路径。每个功能都按“输入—处理—输出—关键工程点”组织，便于评委理解样机不是页面演示，而是由真实采集、真实通信、真实模型调用和真实执行器状态共同构成。")
    table_after(doc, p, [
        ["功能", "输入来源", "处理模块", "输出结果", "关键工程点"],
        ["语音唤醒与连续对话", "麦克风I2S音频、“你好小安”唤醒词、20秒录音窗口", "ESP-SR WakeNet、本地录音缓存、百度ASR、术语纠错、豆包聊天模型", "屏幕状态、语音播报、连续追问上下文", "唤醒本地完成；ASR后纠错；TTS播报时关闭唤醒，避免自激"],
        ["实验指导", "用户实验目标、知识卡片、当前环境状态", "实验卡片检索、提示词约束、LLM推理、工具意图解析", "实验模块拆分、器材/参数/接线/排错建议", "以“555方波”等可演示任务验证，回答必须能落到元件和仪器设置"],
        ["环境监管", "DHT22、SGP30、MQ-2、门磁等传感器", "S3预热过滤、滑动平均、基线学习、质量标志；P4状态融合", "温湿度、烟雾、CO2/TVOC、环境状况、基线偏移", "P4不处理原始采样，避免架构重复；预热假数据不触发高风险"],
        ["视觉巡检", "K230固定视角JPEG、手动或定时巡检命令", "P4 USB接收、Web缓存、视觉模型结构化分析", "巡检图片、风险等级、发现项、建议动作", "稳定证据帧优先于实时视频；可处理桌面杂乱、光线不足、疑似烟火"],
        ["人脸准入", "P4 MIPI-CSI摄像头、人脸注册库", "ESP-WHO/ESP-DL检测识别、PPA预览处理、用户库管理", "已授权、陌生人、未检测到人脸、门禁事件", "人脸只用P4摄像头；本地识别保护隐私；与K230巡检职责分开"],
        ["风险大脑", "硬规则风险、基线异常、视觉语义、执行器状态", "Tier1评分、Welford基线、D-S证据融合、场景识别", "融合风险、证据权重、解释文本、处置建议", "给出为什么报警，不只给百分比；冲突证据会降低确定性"],
        ["处置中心", "屏幕按钮、规则联动、智能体低风险工具意图", "P4权限检查、UART命令、状态快照、事件记录", "风扇、蜂鸣器、SG90舵机模拟门禁动作与状态", "门禁不允许语音直接打开；动作完成必须刷新屏幕和Web"],
        ["Web后台与手机推送", "P4状态快照、日报、巡检图像、事件日志", "局域网HTTP服务、二维码入口、推送节流、SD日志", "手机扫码后台、日报推送、风险通知", "推送只发关键事件；网络失败时本地保存，不让系统失效"],
    ], [1.05, 1.65, 1.75, 1.55, 2.1])

    # Add D-S explanation and example under 风险融合与场景识别.
    anchor = find_para(doc, "风险融合与场景识别")
    cursor = insert_h_after(anchor, "D-S证据融合逻辑示例", 3)
    cursor = insert_p_after(cursor,
        "D-S证据融合可以理解为“多个证据源分别投票，但每个证据源的可信度不同，而且允许保留不确定”。本系统把判断集合简化为三类：安全S、风险R、不确定U。每一路证据先根据当前数据生成风险分数，再乘以可靠度形成质量分配。例如传感器硬规则可靠度为0.85，若烟雾和温度都接近正常，它会把较多质量分给安全；若MQ-2明显升高，它会把更多质量分给风险；如果传感器处在预热期或数据过旧，则更多质量留给不确定。")
    cursor = insert_p_after(cursor,
        "举例说明：实验台刚打开热风枪，MQ-2烟雾值从基线150升到260，但尚未超过硬阈值；K230画面光线较暗，视觉模型只返回“待复核”；温度也没有明显升高。此时硬规则风险低，基线异常中等，视觉证据不确定。D-S融合结果不会直接给高危报警，而会显示“注意/待复核”，建议重新拍摄并观察气味或烟雾变化。这样可以避免单个传感器轻微漂移造成误报。")
    cursor = insert_p_after(cursor,
        "再看高风险场景：MQ-2显著超过基线并接近阈值，温度同步上升，K230巡检图像识别到疑似烟雾或明火。此时传感器硬规则、基线异常和视觉语义都支持风险R，D-S融合后风险质量会集中到R，P4进入预警或告警状态，并触发蜂鸣器、小风扇、手机推送和日报记录。这个例子体现了融合算法的价值：不是某一个数值说了算，而是多源证据一致时提高置信度，证据冲突时降低确定性并要求复核。")
    table_after(doc, cursor, [
        ["示例场景", "传感器硬规则", "自适应基线", "视觉巡检", "融合结论", "系统动作"],
        ["正常实验", "温湿度、烟雾、CO2均在安全区间", "接近历史基线，z-score较小", "画面清晰，无杂乱/烟火", "低风险", "仅显示状态并写入日报"],
        ["轻微异常", "未超过硬阈值", "烟雾或CO2相对基线轻度偏移", "光线暗或画面待复核", "注意/待复核", "提示重新巡检或人工观察，不频繁推送"],
        ["行为风险", "环境值正常", "基线稳定", "桌面杂乱、通道遮挡或工具未归位", "管理类风险", "语音提醒、Web显示、日报记录"],
        ["疑似火烟", "烟雾升高，温度可能上升", "烟雾z-score明显偏离", "识别疑似烟雾/火焰", "预警/告警", "蜂鸣器、小风扇、手机推送、日报证据闭环"],
        ["证据冲突", "传感器高但视觉正常，或视觉异常但传感器正常", "看偏移方向和持续时间", "结合置信度判断", "不确定性提高", "显示冲突原因，建议复核，不直接扩大处置"],
    ], [1.1, 1.45, 1.45, 1.45, 1.15, 1.85])

    # Add implementation details for the demo experiment.
    anchor = find_para(doc, "实验指导与故障排查")
    cursor = insert_h_after(anchor, "555方波演示任务实现", 3)
    cursor = insert_p_after(cursor,
        "为了让语音智能体显得有实际帮助，演示任务建议固定为“用555定时器输出约1kHz方波”。小安的回答不应只说“连接电阻电容”，而要按工程步骤引导：先确认NE555供电为5V并在电源脚附近加0.1uF退耦电容；再说明2脚和6脚相连形成阈值/触发节点，7脚接充放电电阻网络，3脚为方波输出；然后给出频率估算公式f≈1.44/((RA+2RB)C)，并提供一组容易找到的元件值，如C=10nF、RA=10kΩ、RB=68kΩ时频率约1kHz量级；最后提醒用示波器10X探头测3脚，先看幅度和频率，再根据实际偏差调整RB或C。")
    cursor = insert_p_after(cursor,
        "如果学生追问“需要RC滤波或运放吗”，小安应解释：555本身输出就是方波，不需要RC滤波；如果要把方波变成近似三角波或正弦波，才需要积分/滤波和缓冲；如果负载较重或需要幅度调节，可加运放或三极管缓冲。这样的回答能体现智能体理解实验目标，而不是机械复述安全提示。")

    doc.save(DOC)
    print(DOC)


if __name__ == "__main__":
    main()
