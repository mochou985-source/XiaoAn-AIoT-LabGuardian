from __future__ import annotations

from pathlib import Path

import docx
from docx.enum.section import WD_SECTION_START
from docx.enum.table import WD_CELL_VERTICAL_ALIGNMENT, WD_TABLE_ALIGNMENT
from docx.enum.text import WD_ALIGN_PARAGRAPH, WD_BREAK
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Inches, Pt, RGBColor


TEMPLATE = Path(r"C:\Users\1\Desktop\物联网竞赛\物联网竞赛模板.docx")
OUT = Path(r"C:\Users\1\Desktop\物联网竞赛\小安AIoT实验智护系统_设计文档_重做版.docx")


TITLE = "小安AIoT实验智护系统"
TEAM = [
    ("学校名称：", ""),
    ("团队名称：", ""),
    ("", ""),
    ("队长：", ""),
    ("队员1：", ""),
    ("队员2：", ""),
    ("队员3：", ""),
]


def clear_body(doc: docx.Document) -> None:
    body = doc._body._body
    for child in list(body):
        if child.tag != qn("w:sectPr"):
            body.remove(child)


def set_font(run, size=10.5, bold=None, color=None, font="宋体"):
    run.font.name = font
    run._element.rPr.rFonts.set(qn("w:eastAsia"), font)
    run._element.rPr.rFonts.set(qn("w:ascii"), "Times New Roman")
    run._element.rPr.rFonts.set(qn("w:hAnsi"), "Times New Roman")
    run.font.size = Pt(size)
    if bold is not None:
        run.bold = bold
    if color:
        run.font.color.rgb = RGBColor.from_string(color)


def add_p(doc, text="", style=None, align=None, first_line=True, size=10.5, bold=False):
    p = doc.add_paragraph(style=style)
    if align is not None:
        p.alignment = align
    pf = p.paragraph_format
    pf.line_spacing = 1.25
    pf.space_after = Pt(5)
    if first_line:
        pf.first_line_indent = Pt(21)
    r = p.add_run(text)
    set_font(r, size=size, bold=bold)
    return p


def add_heading(doc, text, level):
    p = doc.add_heading(text, level=level)
    p.paragraph_format.first_line_indent = None
    p.paragraph_format.space_before = Pt(8 if level > 1 else 12)
    p.paragraph_format.space_after = Pt(6)
    for r in p.runs:
        set_font(r, size={1: 14, 2: 12.5, 3: 11.5}.get(level, 10.5), bold=True, color="1F4E79")
    return p


def page_break(doc):
    p = doc.add_paragraph()
    p.add_run().add_break(WD_BREAK.PAGE)


def set_cell(cell, text, header=False):
    cell.text = ""
    p = cell.paragraphs[0]
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER if header else WD_ALIGN_PARAGRAPH.LEFT
    r = p.add_run(text)
    set_font(r, size=9 if not header else 9.5, bold=header, color="FFFFFF" if header else None)
    p.paragraph_format.line_spacing = 1.12
    p.paragraph_format.space_after = Pt(0)
    cell.vertical_alignment = WD_CELL_VERTICAL_ALIGNMENT.CENTER
    if header:
        pr = cell._tc.get_or_add_tcPr()
        shd = OxmlElement("w:shd")
        shd.set(qn("w:fill"), "1F4E79")
        pr.append(shd)


def add_table(doc, title, rows, widths=None):
    cap = add_p(doc, title, align=WD_ALIGN_PARAGRAPH.CENTER, first_line=False, size=10, bold=True)
    cap.paragraph_format.space_before = Pt(6)
    table = doc.add_table(rows=len(rows), cols=len(rows[0]))
    table.style = "Table Grid"
    table.alignment = WD_TABLE_ALIGNMENT.CENTER
    table.autofit = False
    for ri, row in enumerate(rows):
        for ci, text in enumerate(row):
            set_cell(table.cell(ri, ci), text, ri == 0)
            if widths:
                table.cell(ri, ci).width = Inches(widths[ci])
    add_p(doc, "", first_line=False)
    return table


def add_toc(doc):
    add_p(doc, "目  录", align=WD_ALIGN_PARAGRAPH.CENTER, first_line=False, size=16, bold=True)
    p = doc.add_paragraph()
    p.paragraph_format.first_line_indent = None
    begin = OxmlElement("w:fldChar")
    begin.set(qn("w:fldCharType"), "begin")
    instr = OxmlElement("w:instrText")
    instr.set(qn("xml:space"), "preserve")
    instr.text = r'TOC \o "1-3" \h \z \u'
    sep = OxmlElement("w:fldChar")
    sep.set(qn("w:fldCharType"), "separate")
    end = OxmlElement("w:fldChar")
    end.set(qn("w:fldCharType"), "end")
    r1 = p.add_run()
    r1._r.append(begin)
    r2 = p.add_run()
    r2._r.append(instr)
    r3 = p.add_run()
    r3._r.append(sep)
    r4 = p.add_run("请在 Word 中右键选择“更新域”，生成最新目录。")
    set_font(r4, 10.5)
    r5 = p.add_run()
    r5._r.append(end)
    page_break(doc)


def update_fields_on_open(doc):
    settings = doc.settings.element
    update = settings.find(qn("w:updateFields"))
    if update is None:
        update = OxmlElement("w:updateFields")
        settings.append(update)
    update.set(qn("w:val"), "true")


def add_cover(doc):
    add_p(doc, "全国大学生物联网设计竞赛", align=WD_ALIGN_PARAGRAPH.CENTER, first_line=False, size=16, bold=True)
    for _ in range(3):
        add_p(doc, "", first_line=False)
    add_p(doc, TITLE, style="Title", align=WD_ALIGN_PARAGRAPH.CENTER, first_line=False, size=22, bold=True)
    for _ in range(3):
        add_p(doc, "", first_line=False)
    table = doc.add_table(rows=len(TEAM), cols=2)
    table.style = "Table Grid"
    table.alignment = WD_TABLE_ALIGNMENT.CENTER
    for i, (k, v) in enumerate(TEAM):
        set_cell(table.cell(i, 0), k)
        set_cell(table.cell(i, 1), v)
    for _ in range(2):
        add_p(doc, "", first_line=False)
    add_p(doc, "全国大学生物联网设计竞赛组委会", align=WD_ALIGN_PARAGRAPH.CENTER, first_line=False, size=12)
    add_p(doc, "2026年7月", align=WD_ALIGN_PARAGRAPH.CENTER, first_line=False, size=12)
    page_break(doc)


def add_abstract(doc):
    add_p(doc, TITLE, align=WD_ALIGN_PARAGRAPH.CENTER, first_line=False, size=16, bold=True)
    add_heading(doc, "摘  要", 1)
    add_p(doc,
        "摘  要：本作品面向高校基础实验教学与实验室安全管理，设计并实现“小安AIoT实验智护系统”。系统以ESP32-P4为中控核心，不把作品定位为普通环境报警器，而是构建“语音实验智能体 + AIoT安全监管底座”的一体化样机。学生通过“你好小安”无接触唤醒后，可以自然语言说明实验目标和现场问题，例如“我要用555定时器搭建1kHz方波”。系统结合本地实验知识卡片、传感器状态、巡检图像和云端大模型能力，给出器材准备、连接顺序、参数估算、仪器设置、故障排查和安全提醒，并支持连续追问。",
    )
    add_p(doc,
        "系统采用P4主控中枢、S3可信传感、K230视觉巡检、云端模型增强的分层架构。ESP32-S3负责温湿度、烟雾、CO2/TVOC等数据的预热过滤、滑动滤波和基线处理；K230通过USB提供巡检图像证据帧；P4本地摄像头完成人脸注册与验证；豆包聊天模型承担实验指导、日报生成和复杂语义理解，豆包视觉模型承担巡检图像复核。风险判断采用硬阈值、Welford在线基线、D-S证据融合和视觉语义复核相结合的方法，既避免单一传感器误报，也能在多源证据一致时快速提升告警等级。系统还提供本地Web后台、手机推送、安全日报、小风扇、蜂鸣器和SG90舵机模拟门禁等闭环功能，形成“听得懂实验、看得见现场、解释得清风险、能闭环处置”的实验室智能体原型。",
    )
    add_p(doc, "关键词：语音智能体；实验指导；ESP32-P4；AIoT；D-S证据融合；多模态感知；实验室安全", first_line=False)
    page_break(doc)


def build_content(doc):
    add_toc(doc)

    add_heading(doc, "1 设计需求分析", 1)
    add_heading(doc, "1.1 实验教学与安全监管痛点", 2)
    add_heading(doc, "1.1.1 传统实验指导难以随时到位", 3)
    add_p(doc, "高校电子类基础实验往往包含信号源、示波器、电源、传感器、单片机和执行器等多个环节。学生最常遇到的问题不是完全不会，而是连接顺序、量程选择、波形异常、器件极性和安全边界等细节无法及时确认。教师和助教无法对每个工位进行全时段一对一指导，纸质说明书又缺少针对当前问题的追问与解释，导致实验效率低、故障定位慢，也容易引发误接线、短路、过热等风险。")
    add_heading(doc, "1.1.2 现有实验室监管缺少交互能力", 3)
    add_p(doc, "现有实验室监管系统通常以阈值报警、视频查看和门禁记录为主，能够发现部分异常，却难以解释“为什么危险、下一步应该怎么做”。如果参赛作品只展示温湿度、烟雾、人脸识别和Web后台，容易与常见物联网监控系统同质化。本作品把“可用的实验指导能力”作为核心功能，让安全监管嵌入实验过程，而不是在实验之外单独报警。")
    add_heading(doc, "1.2 需求分析", 2)
    add_heading(doc, "1.2.1 智能实验指导需求", 3)
    add_p(doc, "系统需要支持无接触唤醒、自然语音输入、语音识别、多轮上下文保持和实验知识检索。语音智能体不能只回答百科问题，还应能把实验任务拆成可执行步骤：确认实验目的，提示所需仪器，给出连接顺序，提醒量程与极性，解释异常现象，并在学生追问时延续上一轮上下文。屏幕只显示关键要点和状态，详细内容通过语音播报，保证双手操作时仍可使用。")
    add_heading(doc, "1.2.2 安全监管与可靠运行需求", 3)
    add_p(doc, "安全监管部分需要做到低误报、可解释、可落地。传感器采集端应负责预热期过滤、滑动滤波和自适应基线处理，避免开机假数据直接触发P4端风险。P4接收S3输出的可信环境状态、风险分量和质量标志；K230负责巡检图像采集；P4本地摄像头负责身份准入；云端模型用于实验语义和复杂图像分析。")
    add_heading(doc, "1.3 设计目标", 2)
    add_p(doc, "本作品目标是实现一台可放置在实验室工位或门口的智能中控：学生通过“小安”完成实验指导和连续问答，管理员通过屏幕、Web和手机推送掌握环境与事件，系统在异常时能够解释风险、执行基础处置并生成日报。设计原则包括端侧稳定优先、功能边界清晰、结果可解释、样机可演示和后续可扩展。")

    add_heading(doc, "2 特色与创新", 1)
    add_p(doc, "本作品的创新不再停留在“多传感器+大模型报警”，而是把大模型能力转化为实验现场可用的智能体服务。系统让学生在真实实验过程中获得语音指导，同时把环境状态、身份准入、视觉巡检和执行器联动纳入同一闭环。")
    add_heading(doc, "2.1 以语音实验智能体为核心的人机协作", 2)
    add_p(doc, "系统支持“你好小安”唤醒，并在唤醒后进入自然语言任务窗口。学生可以一次性描述多个需求，例如“我要做波形发生器实验，先帮我确认电路模块，再提醒示波器怎么接”。小安先在屏幕显示关键确认，再通过语音给出步骤，并可继续回答“为什么没有波形”“555为什么频率不稳定”等追问。相比普通语音控制开关，本作品的语音交互直接服务实验任务。")
    add_heading(doc, "2.2 多学科知识卡片与上下文连续指导", 2)
    add_p(doc, "知识库采用“实验卡片”形式组织，可放在SD卡中按需检索，初期重点覆盖大学电子实验，后续可扩展到物理、化学等领域。每张卡片包含实验目的、器材清单、连接步骤、参数范围、常见故障、危险动作和检查问题。智能体在回答时先结合卡片保证专业性，再由大模型生成自然语言说明，从而避免纯聊天模型随意发挥。")
    add_heading(doc, "2.3 P4边缘中控的感知-推理-执行闭环", 2)
    add_p(doc, "ESP32-P4负责界面、音频、身份识别、风险融合、Web服务和执行器调度，ESP32-S3负责环境数据采集，K230负责图像巡检采集，ESP32-C6提供网络能力。P4作为主控掌握最终状态，保证作品架构清晰：K230看现场，S3看环境，P4做中控，小安做实验语音入口。")
    add_heading(doc, "2.4 可解释风险融合与手机闭环推送", 2)
    add_p(doc, "风险大脑不直接展示抽象百分比，而是展示证据来源、当前值、权重和结论依据。传感器异常、视觉巡检结果、人脸准入、执行器状态共同形成风险摘要。手机推送只在风险升级、处置完成、日报生成等关键时刻发送结构化消息，包含事件级别、原因、建议动作和后台链接，形成从发现到记录的闭环。")

    add_heading(doc, "3 功能设计", 1)
    add_p(doc, "系统功能围绕“实验指导辅助、安全监管支撑、后台记录闭环”设计。屏幕首页保留风险概览和常用入口，各功能页按应用式布局呈现。")
    add_heading(doc, "3.1 主要功能实现路径", 2)
    add_table(doc, "表3-1  主要功能实现路径", [
        ["功能", "输入来源", "处理模块", "输出结果", "关键工程点"],
        ["语音唤醒与连续对话", "麦克风音频、唤醒词、20秒录音窗口", "WakeNet、百度ASR、术语纠错、豆包聊天模型", "屏幕状态、语音播报、连续追问上下文", "唤醒本地完成；ASR后纠错；TTS播报时关闭唤醒"],
        ["实验指导", "实验目标、知识卡片、当前环境状态", "知识卡片检索、提示词约束、LLM推理、工具意图解析", "器材、参数、接线、排错建议", "以555方波等可演示任务验证，回答必须落到元件和仪器设置"],
        ["环境监管", "DHT22、SGP30、MQ-2、门磁等传感器", "S3预热过滤、滑动平均、基线学习、质量标志", "环境状况、基线偏移、风险分量", "P4不重复处理原始采样，预热假数据不触发高风险"],
        ["视觉巡检", "K230固定视角JPEG、巡检命令", "USB接收、Web缓存、视觉模型分析", "巡检图片、发现项、建议动作", "稳定证据帧优先于实时视频，便于日报和推送闭环"],
        ["人脸准入", "P4摄像头、人脸注册库", "ESP-WHO/ESP-DL检测识别、PPA预览处理", "已授权、陌生人、未检测到人脸", "人脸只用P4摄像头，本地识别保护隐私"],
        ["风险大脑", "硬规则、基线异常、视觉语义、执行器状态", "Tier1评分、Welford基线、D-S融合、场景识别", "融合风险、证据权重、解释文本", "给出为什么报警，不只给百分比"],
        ["处置与推送", "按钮、规则联动、低风险工具意图", "权限检查、UART命令、事件记录、推送节流", "风扇、蜂鸣器、SG90舵机、日报和手机消息", "语音不直接开门；动作后必须刷新屏幕和Web"],
    ], [0.95, 1.45, 1.7, 1.45, 2.05])
    add_heading(doc, "3.2 无接触唤醒与连续对话", 2)
    add_p(doc, "用户说“你好小安”后，系统播报“我在”，进入最长20秒的语音输入窗口；后续通过静音端点检测或点按结束完成录音。若用户继续追问，智能体保持上下文，不要求每轮都重新唤醒。系统加入实验术语纠错和专业播报规则，例如将“剥花生实验”结合上下文修正为“波发生实验/波形发生器实验”，将“555”“LED”“5V”等按专业读法播报。")
    add_heading(doc, "3.3 实验指导与故障排查", 2)
    add_p(doc, "演示场景建议固定为“用555定时器输出约1kHz方波”。小安先确认目标频率、电源电压和器件条件，再说明NE555无稳态振荡结构、充放电电阻网络、输出测量方式和安全注意事项。若学生追问“需要RC滤波或运放吗”，小安应解释：555本身输出方波，不需要RC滤波；若要把方波变成三角波或近似正弦波，才需要积分/滤波和缓冲；若负载较重或需要幅度调节，可加运放或三极管缓冲。")
    add_p(doc, "对于1kHz方波，系统可给出工程估算公式f≈1.44/((RA+2RB)C)。例如C=10nF、RA=10kΩ、RB=68kΩ时，频率约为1kHz量级。智能体还会提醒实际电阻电容误差会导致频率偏移，需要用示波器10X探头测量3脚输出，再根据实测频率微调RB或C。")
    add_heading(doc, "3.4 视觉巡检与环境监管", 2)
    add_p(doc, "K230作为视觉巡检节点，通过USB向P4提供定时或手动巡检图像。P4将图像上传视觉模型，识别画面是否存在明显烟雾、火焰、桌面杂乱、通道遮挡、光线过暗等问题，并将结果显示到智能巡检页和Web后台。S3传感节点上传温湿度、烟雾、CO2/TVOC等处理后的环境状态，支持预热过滤和基线偏移提醒。")
    add_heading(doc, "3.5 身份准入、本地处置与后台闭环", 2)
    add_p(doc, "人脸识别使用P4本地摄像头和本地数据库，提供注册、验证和用户列表。处置中心提供小风扇、蜂鸣器、SG90舵机模拟门禁等功能。安全日报包括环境状况、巡检结论、风险变化、处置记录和改进建议。Web后台用于局域网查看状态、基线偏移、巡检图片和执行器状态；手机推送用于关键告警和日报摘要。")

    add_heading(doc, "4 系统实现", 1)
    add_heading(doc, "4.1 总体技术架构", 2)
    add_p(doc, "本系统的技术架构可以用一句话概括：P4负责中控闭环，S3负责可信传感，K230负责现场取证，云端模型负责复杂语义理解。这样设计不是简单堆硬件，而是把不同处理器放到最适合的位置：实时性强、需要稳定显示和处置的任务放在P4本地；连续采样、预热、滤波和基线学习放在S3；图像采集和安装视角独立出来放在K230；自然语言理解和复杂画面判断交给云端模型。")
    add_p(doc, "P4内部按任务划分为六个软件模块：UI任务负责LVGL页面和状态刷新；音频任务负责I2S麦克风采集、WakeNet唤醒和录音缓冲；AI网络任务负责ASR、聊天模型、视觉模型和日报请求；安全引擎负责硬规则、基线异常、D-S融合和状态机；通信任务负责S3串口、K230 USB、Wi-Fi/Web和手机推送；存储任务负责SD卡日志、日报、字体和知识卡片。")
    add_table(doc, "表4-1  系统分层与职责", [
        ["层级", "主要组成", "职责"],
        ["交互与应用层", "7寸触摸屏、语音播报、本地Web、手机推送", "提供学生实验指导入口、管理员状态查看、事件日报和现场处置入口。"],
        ["P4边缘智能层", "ESP32-P4、LVGL、语音智能体、风险大脑、人脸识别", "统一调度语音、显示、身份、风险融合、云端模型调用和执行器控制。"],
        ["感知与执行层", "S3传感器节点、P4摄像头、K230视觉巡检、小风扇/蜂鸣器/SG90舵机", "采集环境和图像，执行通风、报警、门禁开闭模拟等现场动作。"],
        ["云端能力层", "百度ASR、豆包聊天模型、豆包视觉模型、实验知识卡片", "处理语音识别、复杂语义问答、巡检图像分析、日报生成和知识扩展。"],
    ], [1.2, 2.35, 3.3])
    add_heading(doc, "4.2 端到端数据流", 2)
    add_p(doc, "系统运行时的数据流分为语音流、环境流、视觉流、身份流和处置流。语音流从本地唤醒开始，经过录音、ASR、术语纠错、知识卡片检索、豆包聊天模型推理，再输出屏幕摘要和SYN6988语音播报。环境流从S3采集端开始，先完成预热过滤、滑动滤波、基线学习和异常评分，再以JSON方式发给P4。视觉流由K230按定时或P4请求采集JPEG证据帧，P4缓存到Web并按需提交视觉模型。处置流由P4统一下发，执行器动作后再回到P4刷新页面、Web和日报。")
    add_table(doc, "表4-2  端到端数据流设计", [
        ["链路", "起点", "P4处理", "终点", "设计原因"],
        ["语音实验指导链路", "WakeNet唤醒与麦克风录音", "ASR纠错、工具意图解析、知识卡片增强、LLM调度", "屏幕摘要、TTS播报、工具动作", "把双手操作场景下最常用的人机交互做成核心能力"],
        ["环境安全链路", "S3传感器采样", "接收可信值、质量标志和风险分量，参与融合与展示", "风险大脑、Web、日报", "原始数据在传感端清洗，P4不重复处理采样细节"],
        ["视觉巡检链路", "K230巡检图像", "USB接收JPEG、缓存Web、提交视觉模型、解析结果", "巡检页、Web图片、手机推送、日报证据", "稳定证据帧比低帧率实时流更适合闭环记录"],
        ["身份准入链路", "P4本地摄像头", "ESP-WHO/ESP-DL识别、用户库管理、门禁状态刷新", "人脸页、门禁事件、日报", "身份数据不上传云端，突出端侧隐私保护"],
        ["处置闭环链路", "屏幕按钮、规则联动或智能体工具意图", "权限检查、串口命令、状态快照、事件记录", "风扇、蜂鸣器、SG90舵机、Web/推送", "动作必须可追踪，避免只有控制没有反馈"],
    ], [1.05, 1.3, 2.05, 1.55, 2.0])
    add_heading(doc, "4.3 智能语音体实现", 2)
    add_heading(doc, "4.3.1 唤醒、端点检测与语音链路", 3)
    add_p(doc, "语音输入采用板载麦克风经I2S采集，待机阶段送入ESP-SR WakeNet本地唤醒模型，唤醒词配置为“你好小安”。本地唤醒的价值在于不需要持续上传音频，降低隐私和网络依赖；只有唤醒后才进入最长20秒的录音窗口。录音阶段从左右声道中选择能量更高的有效声道，抽取16kHz、16bit、单声道PCM，符合百度短语音识别接口对采样率、位深和声道的要求。")
    add_p(doc, "端点检测采用“唤醒后窗口 + 静音判断 + 点按结束”的混合策略。学生双手搭电路时可直接说完整任务；如果语句较短，系统检测到一段静音后提前停止，减少等待；如果现场噪声较大，屏幕仍保留点按结束作为兜底。语音播报期间会关闭唤醒监听，避免扬声器把“小安”的回答再次送入麦克风造成误唤醒。")
    add_heading(doc, "4.3.2 Agent工具调用与实验知识库", 3)
    add_p(doc, "智能体不是把ASR文本直接转发给大模型。P4先构造系统提示词，限定小安的角色为“高校基础实验助教和安全监管中控”，要求回答必须包含实验目标确认、模块拆分、连接顺序、测量验证、安全提醒和可追问问题。对于能本地执行的动作，模型必须输出结构化工具意图，而不是直接用自然语言命令执行器。")
    add_p(doc, "实验知识库采用知识卡片组织，字段包括实验名称、适用课程、器材清单、典型电路结构、关键公式、推荐参数、操作步骤、常见故障、危险动作和演示话术。工具调用分为信息类和处置类：信息类包括读取环境状态、生成日报、请求K230巡检、查询知识卡片；处置类包括打开小风扇、蜂鸣器提示、SG90舵机模拟门禁等。门禁不开放给语音直接控制，避免误识别造成不合理动作。")
    add_heading(doc, "4.4 传输层技术", 2)
    add_p(doc, "S3到P4采用串口JSON帧，上报字段不只包含数值，还包含quality、warmup、baseline_ready、risk_component等状态。这样P4不会把SGP30刚上电常见的CO2=400ppm、TVOC=0ppb或MQ-2加热期漂移误判为真实安全状态。P4收到数据后只做时间戳、新鲜度和融合调度，原始采样算法留在S3端，符合“传感器侧先处理，中控侧做决策”的架构边界。")
    add_p(doc, "K230到P4采用USB图像链路。早期UART传图在吞吐、阻塞和画面卡顿上不适合演示，因此改为K230定时或按需输出压缩JPEG，P4作为主控缓存最新图像、更新Web后台，并在用户请求巡检时上传视觉模型。图像不追求实时视频流，而追求稳定的证据帧：一张清晰、有序号、有时间戳的巡检图片比低帧率实时流更容易形成安全日报和手机推送证据。")
    add_heading(doc, "4.5 控制层技术", 2)
    add_heading(doc, "4.5.1 控制层原型与安全边界", 3)
    add_p(doc, "控制层设计强调真实可演示和低压安全。门禁使用SG90舵机进行开闭模拟，小风扇为低压直流风扇，蜂鸣器由S3侧GPIO执行，P4通过串口命令下发控制。文档和演示中不描述继电器或高压强电控制，避免与样机实物不一致。PCB扩展板原型的核心价值是把传感器接口、执行器接口、电源、共地和调试线整理成可维护结构。")
    add_heading(doc, "4.5.2 风险融合与场景识别", 3)
    add_p(doc, "风险融合分三层。第一层是硬规则Tier1，用于烟雾、温度、CO2、门磁等明确安全边界，响应快、可解释；第二层是自适应基线，用Welford在线算法维护温度、湿度、烟雾、CO2/TVOC的均值和方差，用z-score描述当前值相对历史状态的偏移；第三层是D-S证据融合，把传感器硬规则、基线异常和视觉巡检三类证据映射成“安全、风险、不确定”质量函数，再按可靠度进行组合。")
    add_p(doc, "D-S证据融合可以理解为“多个证据源分别投票，但每个证据源的可信度不同，而且允许保留不确定”。当前样机中传感器硬规则可靠度设为0.85，基线异常可靠度设为0.75，视觉语义可靠度设为0.70。若视觉模型只提示光线不足，则作为质量提醒，不直接拉高火灾风险；若视觉提示疑似烟雾，同时MQ-2和基线也偏移，则融合风险显著提高。")
    add_table(doc, "表4-3  D-S证据融合逻辑示例", [
        ["示例场景", "传感器硬规则", "自适应基线", "视觉巡检", "融合结论", "系统动作"],
        ["正常实验", "各项在安全区间", "接近历史基线", "画面清晰，无杂乱/烟火", "低风险", "仅显示状态并写入日报"],
        ["轻微异常", "未超过硬阈值", "烟雾或CO2轻度偏移", "光线暗或画面待复核", "注意/待复核", "提示重新巡检或人工观察，不频繁推送"],
        ["行为风险", "环境值正常", "基线稳定", "桌面杂乱、通道遮挡或工具未归位", "管理类风险", "语音提醒、Web显示、日报记录"],
        ["疑似火烟", "烟雾升高，温度可能上升", "烟雾z-score明显偏离", "识别疑似烟雾/火焰", "预警/告警", "蜂鸣器、小风扇、手机推送、日报证据闭环"],
        ["证据冲突", "传感器高但视觉正常，或视觉异常但传感器正常", "看偏移方向和持续时间", "结合置信度判断", "不确定性提高", "显示冲突原因，建议复核"],
    ], [1.05, 1.35, 1.35, 1.35, 1.1, 1.75])
    add_heading(doc, "4.5.3 执行器联动", 3)
    add_p(doc, "处置中心支持小风扇、蜂鸣器、SG90舵机模拟门禁等执行器控制，并在每次动作后刷新屏幕状态和Web状态。低风险以提示和日报记录为主，中风险建议人工确认，高风险触发蜂鸣器、小风扇和手机推送。执行器状态被纳入日报，便于赛场演示“发现—处置—记录”的闭环。")
    add_heading(doc, "4.6 应用与智能层技术", 2)
    add_heading(doc, "4.6.1 云端大模型与端侧降级", 3)
    add_p(doc, "云端模型分为聊天模型和视觉模型两类。聊天模型面向实验指导、复杂问答、意图理解和日报生成；视觉模型面向K230巡检图像的语义分析。P4发送给聊天模型的内容包含系统角色、实验知识卡片、当前环境摘要、可调用工具和安全边界；P4发送给视觉模型的内容包含JPEG图像和电子实验室巡检提示词，要求返回风险等级、置信度、发现项、原因和建议动作。")
    add_p(doc, "端侧降级是样机可靠性的关键。网络失败时，小安仍能显示本地状态、执行硬规则、控制执行器、记录事件；ASR失败时，触摸录音和页面按钮仍可用；视觉模型失败时，K230图像仍会缓存到Web后台，日报中标记“巡检待复核”。")
    add_heading(doc, "4.6.2 数据处理与可视化", 3)
    add_p(doc, "Web后台按现场状态、环境基线、风险融合、巡检证据、事件日报和处置控制组织。环境参数不强行画在同一坐标轴上，因为温度、湿度、CO2、烟雾ADC的单位和量级不同；更适合用分卡片趋势、基线均值、z-score偏移和风险条表达。手机推送遵循“少而有意义”的原则，只在风险升级、视觉高风险、设备离线恢复和日报生成等场景推送。")

    add_heading(doc, "5 其他内容", 1)
    add_heading(doc, "5.1 作品原型与硬件选型", 2)
    add_p(doc, "作品原型由P4触摸中控、S3传感节点、K230视觉巡检节点、执行器模块和PCB扩展板原型组成。P4中控面向学生和管理员，承担语音智能体、人脸识别、风险融合、Web后台和推送调度；S3节点贴近实验台采集环境数据；K230固定在可观察实验台或通道的位置，提供巡检图片；执行器用于模拟通风、报警和门禁处置。")
    add_table(doc, "表5-1  作品原型与PCB扩展板设计", [
        ["原型模块", "实物/PCB接口", "功能定位与落地说明"],
        ["P4中控屏", "ESP32-P4-Function-EV-Board、7寸MIPI触摸屏、P4摄像头", "语音智能体、界面、人脸识别、风险融合、Web与推送调度；所有节点状态最终汇聚到P4显示和记录。"],
        ["S3传感采集区", "UART、I2C、ADC、单总线接口，连接DHT22/SGP30/MQ-2", "采集环境数据并完成预热、滤波、基线和风险分量计算；传感器侧先处理，P4只接收可信状态。"],
        ["K230视觉巡检区", "5V供电接口、USB数据接口、固定支架", "定时或手动上传巡检图像，供视觉大模型分析；K230只做巡检图像节点，不承担人脸识别。"],
        ["执行器驱动区", "小风扇控制接口、蜂鸣器、SG90舵机PWM端子", "模拟通风、报警和门禁开闭；支持屏幕手动控制和规则联动，状态回传P4。"],
        ["存储扩展区", "MicroSD卡", "存放实验知识卡片、日志、字体资源和巡检缓存；便于扩展多学科实验知识库。"],
    ], [1.3, 2.25, 3.55])
    add_heading(doc, "5.2 测试与验证", 2)
    add_p(doc, "测试数据按可拍摄、可复现、可解释的原则设计。语音类测试关注唤醒率、识别纠错、连续对话和TTS专业读法；传感器类测试关注预热期屏蔽、页面实时刷新、基线建立和偏移解释；视觉类测试关注K230图像是否缓存到Web、VLM是否返回结构化结果；闭环类测试关注手机推送、日报和执行器状态是否一致。")
    add_table(doc, "表5-2  样机测试设计", [
        ["测试维度", "建议样本", "记录指标", "合格判定"],
        ["语音智能体", "唤醒20次，方波/555/LED/PWM各2轮追问", "唤醒成功率、ASR纠错、首句响应、TTS术语读法", "能无接触进入聆听，回答围绕实验任务且可连续追问"],
        ["环境与基线", "预热期、稳定期、扰动期各10分钟", "温湿度、烟雾、CO2/TVOC、基线均值、z-score", "预热期不上报高风险，稳定后偏移解释与现场一致"],
        ["视觉巡检", "正常、光线暗、桌面杂乱、疑似烟雾图片各3次", "JPEG大小、Web显示、VLM等级、建议动作", "图片可见，低置信度能提示补拍，高风险能形成推送/日报证据"],
        ["身份准入", "注册用户、陌生人、无人脸各10次", "检测框、相似度、用户数、门禁模拟状态", "本地识别结果和状态栏实时一致"],
        ["闭环处置", "风扇、蜂鸣器、SG90舵机、日报推送各5次", "动作状态、Web刷新、手机消息、SD记录", "动作、显示、推送、日报四者一致"],
    ], [1.25, 1.8, 2.2, 2.15])
    add_heading(doc, "5.3 应用前景", 2)
    add_p(doc, "本作品可用于高校电子实验室、开放创新实验室和社团创客空间。相较于传统监控系统，小安AIoT实验智护系统能够在学生操作过程中提供指导，减少低级错误和重复求助；相较于单纯AI聊天机器人，它又具备真实传感、身份、巡检、处置和日报闭环。后续扩展电子、物理、化学实验知识卡片后，可形成面向多学科实验教学的低成本智能助教平台。")

    add_heading(doc, "6 参考文献", 1)
    refs = [
        "[1] 教育部办公厅. 高等学校实验室安全规范[Z/OL]. 教科信厅函〔2023〕5号, 2023-02-08. https://www.moe.gov.cn/srcsite/A16/moe_784/202302/t20230220_1045998.html",
        "[2] 乐鑫信息科技（上海）股份有限公司. ESP32-P4-Function-EV-Board 用户指南[EB/OL]. https://documentation.espressif.com/projects/esp-dev-kits/zh_CN/latest/esp32p4/esp32-p4-function-ev-board/index.html",
        "[3] 乐鑫信息科技（上海）股份有限公司. ESP32-P4 芯片 ESP-IDF 编程指南[EB/OL]. https://documentation.espressif.com/esp-idf/zh_CN/latest/esp32p4/index.html",
        "[4] 乐鑫信息科技（上海）股份有限公司. 像素处理加速器（PPA）- ESP32-P4[EB/OL]. https://docs.espressif.com/projects/esp-idf/zh_CN/latest/esp32p4/api-reference/peripherals/ppa.html",
        "[5] 乐鑫信息科技（上海）股份有限公司. 摄像头控制器驱动程序 - ESP32-P4[EB/OL]. https://docs.espressif.com/projects/esp-idf/zh_CN/stable/esp32p4/api-reference/peripherals/camera_driver.html",
        "[6] 乐鑫信息科技（上海）股份有限公司. ESP-SR 入门指南[EB/OL]. https://docs.espressif.com/projects/esp-sr/zh_CN/latest/esp32/getting_started/readme.html",
        "[7] Espressif Systems. ESP-WHO 中文说明文档[EB/OL]. https://github.com/espressif/esp-who/blob/master/README_CN.md",
        "[8] 百度智能云. 短语音识别标准版 API 文档[EB/OL]. https://cloud.baidu.com/doc/SPEECH/s/Jlbxdezuf",
        "[9] 火山引擎. 豆包视觉理解模型及 ChatCompletions API 相关文档[EB/OL]. https://developer.volcengine.com/ ; https://doubao.apifox.cn/6107498m0",
        "[10] Sensirion AG. SGP30 Multi-gas Sensor Datasheet and Product Information[EB/OL]. https://sensirion.com/products/catalog/SGP30",
        "[11] 孙洁娣, 温江涛, 靳世久. 基于D-S证据理论的管道安全监测数据融合技术的研究[J]. 传感技术学报, 2007.",
        "[12] 杨启明, 张立明, 等. 基于D-S证据理论的管道多传感器数据融合[J]. 油气储运, 2014, 33(3).",
        "[13] Welford B P. Note on a Method for Calculating Corrected Sums of Squares and Products[J]. Technometrics, 1962.",
        "[14] 余鹏, 李艳. 基于数智融合驱动的高校实验室安全管理体系研究[J]. 中国高校科技, 2026(2).",
        "[15] 樊峰鑫, 周兵. 基于ZigBee无线传感网络的高校实验室智能化安全管理方案设计[J]. 网络安全技术与应用, 2022(1):77-78.",
    ]
    for ref in refs:
        p = add_p(doc, ref, first_line=False)
        p.paragraph_format.left_indent = Pt(18)
        p.paragraph_format.first_line_indent = Pt(-18)


def main():
    doc = docx.Document(TEMPLATE)
    clear_body(doc)
    update_fields_on_open(doc)
    add_cover(doc)
    add_abstract(doc)
    build_content(doc)
    doc.save(OUT)
    print(OUT)


if __name__ == "__main__":
    main()
