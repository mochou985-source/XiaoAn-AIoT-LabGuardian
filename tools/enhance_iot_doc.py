from __future__ import annotations

import shutil
from pathlib import Path

import docx
from docx.enum.table import WD_TABLE_ALIGNMENT, WD_CELL_VERTICAL_ALIGNMENT
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Pt, RGBColor, Inches


SRC = Path(r"C:\Users\1\Desktop\物联网竞赛\小安AIoT实验智护系统_设计文档_优化版.docx")
OUT = Path(r"C:\Users\1\Desktop\物联网竞赛\小安AIoT实验智护系统_设计文档_详尽版.docx")
BACKUP = Path(r"C:\Users\1\Desktop\物联网竞赛\小安AIoT实验智护系统_设计文档_优化版_备份.docx")


def set_doc_update_fields(doc: docx.Document) -> None:
    settings = doc.settings.element
    update = settings.find(qn("w:updateFields"))
    if update is None:
        update = OxmlElement("w:updateFields")
        settings.append(update)
    update.set(qn("w:val"), "true")


def set_run_font(run, size: float | None = None, bold: bool | None = None, color: str | None = None) -> None:
    run.font.name = "宋体"
    run._element.rPr.rFonts.set(qn("w:eastAsia"), "宋体")
    run._element.rPr.rFonts.set(qn("w:ascii"), "Times New Roman")
    run._element.rPr.rFonts.set(qn("w:hAnsi"), "Times New Roman")
    if size is not None:
        run.font.size = Pt(size)
    if bold is not None:
        run.bold = bold
    if color:
        run.font.color.rgb = RGBColor.from_string(color)


def style_paragraph(p, first_line: bool = True) -> None:
    fmt = p.paragraph_format
    fmt.space_before = Pt(0)
    fmt.space_after = Pt(5)
    fmt.line_spacing = 1.25
    if first_line:
        fmt.first_line_indent = Pt(21)
    for r in p.runs:
        set_run_font(r, 10.5)


def insert_paragraph_after(paragraph, text: str, style: str | None = None, first_line: bool = True):
    new_p = OxmlElement("w:p")
    paragraph._p.addnext(new_p)
    p = docx.text.paragraph.Paragraph(new_p, paragraph._parent)
    if style:
        p.style = style
    run = p.add_run(text)
    set_run_font(run, 10.5)
    style_paragraph(p, first_line=first_line)
    return p


def insert_heading_after(paragraph, text: str, level: int = 3):
    p = insert_paragraph_after(paragraph, text, style=f"Heading {level}", first_line=False)
    for r in p.runs:
        set_run_font(r, 12 if level == 3 else 14, bold=True, color="1F4E79")
    p.paragraph_format.space_before = Pt(8)
    p.paragraph_format.space_after = Pt(4)
    return p


def move_table_after(table, paragraph):
    tbl = table._tbl
    table._element.getparent().remove(table._element)
    paragraph._p.addnext(tbl)


def shade_cell(cell, fill: str):
    tc_pr = cell._tc.get_or_add_tcPr()
    shd = tc_pr.find(qn("w:shd"))
    if shd is None:
        shd = OxmlElement("w:shd")
        tc_pr.append(shd)
    shd.set(qn("w:fill"), fill)


def set_cell_text(cell, text: str, header: bool = False):
    cell.text = ""
    p = cell.paragraphs[0]
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER if header else WD_ALIGN_PARAGRAPH.LEFT
    run = p.add_run(text)
    set_run_font(run, 9.2 if not header else 9.5, bold=header, color="FFFFFF" if header else None)
    p.paragraph_format.line_spacing = 1.15
    p.paragraph_format.space_after = Pt(0)
    cell.vertical_alignment = WD_CELL_VERTICAL_ALIGNMENT.CENTER
    if header:
        shade_cell(cell, "1F4E79")


def add_table_after(doc, paragraph, rows: list[list[str]], widths: list[float] | None = None):
    table = doc.add_table(rows=len(rows), cols=len(rows[0]))
    table.style = "Table Grid"
    table.alignment = WD_TABLE_ALIGNMENT.CENTER
    table.autofit = False
    for ri, row in enumerate(rows):
        for ci, text in enumerate(row):
            set_cell_text(table.cell(ri, ci), text, header=(ri == 0))
            if widths:
                table.cell(ri, ci).width = Inches(widths[ci])
    move_table_after(table, paragraph)
    return table


def find_para(doc, exact: str):
    for p in doc.paragraphs:
        if p.text.strip() == exact:
            return p
    raise RuntimeError(f"paragraph not found: {exact}")


def replace_after_heading(doc, heading: str, paragraphs: list[str]):
    h = find_para(doc, heading)
    cursor = h
    for text in reversed(paragraphs):
        pass
    for text in paragraphs:
        cursor = insert_paragraph_after(cursor, text)
    return cursor


def replace_references(doc):
    start = None
    for i, p in enumerate(doc.paragraphs):
        if p.text.strip() == "参考文献":
            start = i
            break
    if start is None:
        raise RuntimeError("参考文献 heading not found")
    body = doc._body._body
    to_remove = []
    for p in doc.paragraphs[start + 1 :]:
        if p.text.strip().startswith("["):
            to_remove.append(p._element)
    for el in to_remove:
        body.remove(el)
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
    cursor = doc.paragraphs[start]
    for ref in refs:
        cursor = insert_paragraph_after(cursor, ref, first_line=False)
        cursor.paragraph_format.left_indent = Pt(18)
        cursor.paragraph_format.first_line_indent = Pt(-18)


def main() -> None:
    if not BACKUP.exists():
        shutil.copy2(SRC, BACKUP)
    doc = docx.Document(SRC)
    set_doc_update_fields(doc)

    # Refresh abstract with a more complete engineering summary.
    for p in doc.paragraphs:
        if p.text.startswith("摘  要：本作品面向"):
            p.text = (
                "摘  要：本作品面向高校基础实验教学与实验室安全管理，设计并实现“小安AIoT实验智护系统”。"
                "系统不是单纯的环境报警器，而是以语音实验智能体为核心，将实验指导、安全感知、身份准入、视觉巡检、Web后台和手机推送整合到一台ESP32-P4中控样机中。"
                "学生说出“你好小安”后，可用自然语言说明实验目标或遇到的问题，例如波形发生器、555定时器、LED/PWM调光、ADC采样等基础实验；系统通过本地WakeNet唤醒、百度短语音识别、术语纠错、实验知识卡片检索和豆包大模型推理，给出连接顺序、仪器设置、参数估算、关键风险和故障排查建议，并用屏幕显示要点、语音播报详细内容。"
                "安全监管底座由ESP32-S3传感节点、K230视觉巡检节点、P4本地人脸识别和执行器联动组成。S3负责温湿度、烟雾、CO2/TVOC等数据的预热屏蔽、滤波和自适应基线处理；P4负责风险融合、状态机、界面和本地Web；K230通过USB上传巡检图像，由P4转交视觉大模型复核桌面杂乱、光线不足、疑似烟雾/火焰和通道遮挡等场景；P4摄像头完成人脸注册与验证，保护准入隐私。"
                "风险判断采用硬阈值、基线偏移、D-S证据融合和视觉语义复核相结合的方式，避免单一传感器误报，并在风险升级、处置完成和日报生成时输出可解释结果。系统支持小风扇、蜂鸣器、SG90舵机模拟门禁、本地Web后台、安全日报和手机推送，形成“听得懂实验、看得见现场、解释得清风险、能闭环处置”的AIoT实验室样机。"
            )
            style_paragraph(p)
            break

    replace_after_heading(doc, "总体架构", [
        "总体架构采用“P4主控中枢 + S3环境感知 + K230视觉巡检 + 云端大模型”的分工。P4并不把K230或云端模型作为独立系统，而是把它们纳入统一调度：所有传感器状态、图像巡检结果、语音任务、执行器动作和日报记录最终都回到P4，保证评委观看时能够理解“谁采集、谁判断、谁执行、谁记录”。",
        "P4内部按任务划分为六个软件模块：UI任务负责LVGL页面和状态刷新；音频任务负责I2S麦克风采集、WakeNet唤醒和录音缓冲；AI网络任务负责ASR、聊天模型、视觉模型和日报请求；安全引擎负责硬规则、基线异常、D-S融合和状态机；通信任务负责S3串口、K230 USB、Wi-Fi/Web和手机推送；存储任务负责SD卡日志、日报、字体和知识卡片。各任务之间通过队列、事件位和状态快照传递数据，避免云端HTTPS请求阻塞人脸识别或UI刷新。",
        "系统分层的关键是边界清楚。S3只输出处理后的可信环境数据，不在P4端重复做原始采样；K230只作为巡检摄像节点，不参与P4人脸识别；P4本地摄像头只用于身份准入；豆包聊天模型负责实验指导和日报语言组织，豆包视觉模型负责复杂画面语义判断。这样既能突出P4主控能力，又避免把多个开发板堆叠成松散演示。"
    ])

    h = find_para(doc, "总体架构")
    add_table_after(doc, h, [
        ["模块", "部署位置", "输入", "输出", "工程作用"],
        ["语音实验智能体", "ESP32-P4 + 云端模型", "唤醒词、ASR文本、实验知识卡片、环境状态", "屏幕摘要、语音播报、工具调用指令", "作品核心交互入口，体现“实验助教”差异化"],
        ["环境感知与基线", "ESP32-S3传感节点", "DHT22、SGP30、MQ-2原始数据", "滤波值、预热/质量标志、异常评分", "先在采集端清洗数据，降低P4负担和误报"],
        ["视觉巡检", "K230 + P4 USB", "实验台图像、手动/定时巡检命令", "JPEG证据、巡检序号、VLM结构化结论", "让系统具备看现场的能力，补足传感器无法表达的桌面状态"],
        ["身份准入", "P4摄像头 + ESP-WHO/ESP-DL", "本地人脸图像", "已授权、陌生人、未检测到人脸", "不依赖联网核验，适合实验室本地隐私场景"],
        ["风险大脑", "ESP32-P4", "硬规则、基线异常、视觉结果、执行器状态", "融合风险、证据权重、处置建议", "把报警原因讲清楚，支撑Web、推送和日报"],
    ], widths=[1.05, 1.25, 1.65, 1.55, 1.95])

    replace_after_heading(doc, "唤醒、端点检测与语音链路", [
        "语音输入采用板载麦克风经I2S采集，待机阶段送入ESP-SR WakeNet本地唤醒模型，唤醒词配置为“你好小安”。本地唤醒的价值在于不需要持续上传音频，降低隐私和网络依赖；只有唤醒后才进入最长20秒的录音窗口。录音阶段从左右声道中选择能量更高的有效声道，抽取16kHz、16bit、单声道PCM，符合百度短语音识别接口对采样率、位深和声道的要求。",
        "端点检测采用“唤醒后窗口 + 静音判断 + 点按结束”的混合策略。学生双手搭电路时可直接说完整任务；如果语句较短，系统检测到一段静音后提前停止，减少等待；如果现场噪声较大，屏幕仍保留点按结束作为兜底。语音播报期间会关闭唤醒监听，避免扬声器把“小安”的回答再次送入麦克风造成误唤醒。",
        "ASR返回文本后，P4先做实验术语纠错和播报规范化。例如“剥花生实验”会结合实验知识库修正为“波发生实验/波形发生器实验”，“555”按“五五五”处理，“5V”按“五伏”处理，“LED”按字母读法处理。该层不改变大模型能力，但能显著提高演示时的专业感和稳定性。"
    ])

    replace_after_heading(doc, "Agent工具调用与实验知识库", [
        "智能体不是把ASR文本直接转发给大模型。P4先构造系统提示词，限定小安的角色为“高校基础实验助教和安全监管中控”，要求回答必须包含实验目标确认、模块拆分、连接顺序、测量验证、安全提醒和可追问问题。对于能本地执行的动作，模型必须输出结构化工具意图，而不是直接用自然语言命令执行器。",
        "实验知识库采用知识卡片组织，字段包括实验名称、适用课程、器材清单、典型电路结构、关键公式、推荐参数、操作步骤、常见故障、危险动作和演示话术。以555方波实验为例，知识卡片会给出无稳态振荡结构、充放电电阻和电容的频率关系、占空比影响、示波器探头倍率、电源退耦建议和输出负载限制；学生追问“我要1kHz方波”时，小安可以先给出RC参数估算，再提醒实际元件误差会导致频率偏移，需要用示波器校准。",
        "工具调用分为低风险信息类和处置类两级。信息类包括读取环境状态、生成日报、请求K230巡检、查询知识卡片、总结Web地址；处置类包括打开小风扇、蜂鸣器提示、SG90舵机模拟门禁等。门禁不开放给语音直接控制，避免“语音开门”削弱人脸准入的意义，也避免误识别造成不合理动作。"
    ])

    cursor = find_para(doc, "Agent工具调用与实验知识库")
    add_table_after(doc, cursor, [
        ["工具/能力", "触发方式", "返回内容", "安全边界"],
        ["实验知识卡片检索", "用户说明实验目标或追问故障", "器材、连接、参数、排查步骤", "只给指导，不替代教师审批"],
        ["读取环境状态", "询问温湿度、气体状况或日报生成", "S3处理后的可信数据和质量标志", "预热期明确说明数据未稳定"],
        ["请求K230巡检", "用户说检查实验台或点击巡检按钮", "巡检图像、视觉模型摘要、建议动作", "图像只作为复核证据，不单独触发高危执行"],
        ["生成安全日报", "语音或安全简报页触发", "事件、环境、巡检、处置和改进建议", "手机推送节流，失败时保存本地"],
        ["执行器控制", "屏幕处置中心或规则联动", "风扇/蜂鸣器/舵机模拟门禁状态", "语音不直接开门，高风险动作需人工确认"],
    ], widths=[1.35, 1.85, 2.05, 2.15])

    replace_after_heading(doc, "传输层技术", [
        "S3到P4采用串口JSON帧，上报字段不只包含数值，还包含quality、warmup、baseline_ready、risk_component等状态。这样P4不会把SGP30刚上电常见的CO2=400ppm、TVOC=0ppb或MQ-2加热期漂移误判为真实安全状态。P4收到数据后只做时间戳、新鲜度和融合调度，原始采样算法留在S3端，符合“传感器侧先处理，中控侧做决策”的架构边界。",
        "K230到P4采用USB图像链路。早期UART传图在吞吐、阻塞和画面卡顿上不适合演示，因此改为K230定时或按需输出压缩JPEG，P4作为主控缓存最新图像、更新Web后台，并在用户请求巡检时上传视觉模型。图像不追求实时视频流，而追求稳定的证据帧：一张清晰、有序号、有时间戳的巡检图片比低帧率实时流更容易形成安全日报和手机推送证据。",
        "P4联网通过板载ESP32-C6提供Wi-Fi能力。本地Web采用局域网访问，适合比赛现场手机扫码演示；云端请求用于ASR、聊天模型、视觉模型和手机推送。由于P4内部SRAM和网络TLS缓冲有限，系统在ASR/VLM/日报等高内存网络任务期间会暂停部分后台MQTT/Web推送活动，任务结束后恢复，保证语音链路和人脸识别不被网络峰值内存拖垮。"
    ])

    replace_after_heading(doc, "控制层原型与安全边界", [
        "控制层设计强调“真实可演示”和“低压安全”。门禁使用SG90舵机进行开闭模拟，小风扇为低压直流风扇，蜂鸣器由S3侧GPIO执行，P4通过串口命令下发控制。文档和演示中不描述继电器或高压强电控制，避免与样机实物不一致。PCB扩展板原型的核心价值是把传感器接口、执行器接口、电源、共地和调试线整理成可维护结构，而不是把所有功能都做成一次性飞线。",
        "执行器动作都需要回传状态。手动打开风扇后，P4处置中心、首页、Web后台和日报都应看到状态变化；SG90临时开门后到达自动关闭时间，P4也要刷新为关闭状态。这样评委看到的不只是“能动一下”，而是一个具备状态闭环的产品样机。"
    ])

    replace_after_heading(doc, "风险融合与场景识别", [
        "风险融合分三层。第一层是硬规则Tier1，用于烟雾、温度、CO2、门磁等明确安全边界，响应快、可解释；第二层是自适应基线，用Welford在线算法维护温度、湿度、烟雾、CO2/TVOC的均值和方差，用z-score描述当前值相对历史状态的偏移；第三层是D-S证据融合，把传感器硬规则、基线异常和视觉巡检三类证据映射成“安全、风险、不确定”质量函数，再按可靠度进行组合。",
        "采用D-S融合的原因是实验室风险存在不确定性：单一路径数据异常可能只是传感器预热、光照变化或短时扰动；多路证据同时支持同一结论时，系统才应提升风险等级。当前样机中传感器硬规则可靠度设为0.85，基线异常可靠度设为0.75，视觉语义可靠度设为0.70；若视觉模型只提示光线不足，则作为质量提醒，不直接拉高火灾风险；若视觉提示疑似烟雾，同时MQ-2和基线也偏移，则融合风险显著提高。",
        "场景识别用于把数值风险翻译成评委听得懂的结论。例如“温度偏高且湿度高”会提示通风和冷凝风险，“烟雾ADC偏离基线但视觉未见烟雾”会提示复核传感器和现场气味，“桌面杂乱但气体正常”会归类为行为/管理风险而非环境告警。风险大脑页面展示证据来源、当前值、权重和融合原因，避免只显示一个没有解释的百分比。"
    ])

    h = find_para(doc, "风险融合与场景识别")
    add_table_after(doc, h, [
        ["证据源", "样机输入", "主要处理", "风险贡献", "展示方式"],
        ["传感器硬规则", "温度、湿度、烟雾、CO2/TVOC、门磁", "阈值归一化、新鲜度检查、质量标志过滤", "快速发现明确越界", "规则风险、当前值、阈值说明"],
        ["自适应基线", "稳定期后的连续环境数据", "Welford在线均值/方差、z-score偏移", "发现慢性漂移和相对异常", "基线值、偏移条、学习状态"],
        ["视觉巡检", "K230压缩JPEG + VLM结构化结果", "图像质量判断、火烟/杂乱/遮挡/光线复核", "补足传感器看不见的现场语义", "巡检图片、结论、建议动作"],
        ["身份与执行器", "人脸状态、风扇/蜂鸣器/舵机状态", "状态机记录、事件合并、日报归档", "用于闭环解释，不替代环境风险", "事件时间线、处置记录"],
    ], widths=[1.25, 1.7, 2.05, 1.55, 1.55])

    replace_after_heading(doc, "云端大模型与端侧降级", [
        "云端模型分为聊天模型和视觉模型两类。聊天模型面向实验指导、复杂问答、意图理解和日报生成；视觉模型面向K230巡检图像的语义分析。P4发送给聊天模型的内容不是裸文本，而是带有系统角色、实验知识卡片、当前环境摘要、可调用工具和安全边界的提示词；P4发送给视觉模型的内容包含JPEG图像和电子实验室巡检提示词，要求返回结构化字段，如风险等级、置信度、发现项、原因和建议动作。",
        "端侧降级是样机可靠性的关键。网络失败时，小安仍能显示本地状态、执行硬规则、控制执行器、记录事件；ASR失败时，触摸录音和页面按钮仍可用；视觉模型失败时，K230图像仍会缓存到Web后台，日报中标记“巡检待复核”。这种设计保证比赛现场即使校园网或手机热点波动，也不会让整机完全失效。"
    ])

    replace_after_heading(doc, "数据处理与可视化", [
        "Web后台按“现场状态、环境基线、风险融合、巡检证据、事件日报、处置控制”组织。环境参数不强行画在同一坐标轴上，因为温度、湿度、CO2、烟雾ADC的单位和量级不同；更适合用分卡片趋势、基线均值、z-score偏移和风险条表达。这样评委能直接看出“当前值比平时偏离多少”，而不是只看到难以解释的曲线。",
        "手机推送遵循“少而有意义”的原则。正常通行和低价值重复事件只本地记录；风险升级、视觉高风险、设备离线恢复、日报生成等才推送。推送正文包含时间、地点、风险等级、证据来源、系统动作和建议复核项，既能演示远程监管，也避免频繁弹窗影响体验。"
    ])

    replace_after_heading(doc, "测试与验证", [
        "测试数据按“可拍摄、可复现、可解释”的原则设计。语音类测试关注唤醒率、识别纠错、连续对话和TTS专业读法；传感器类测试关注预热期屏蔽、页面实时刷新、基线建立和偏移解释；视觉类测试关注K230图像是否缓存到Web、VLM是否返回结构化结果；闭环类测试关注手机推送、日报和执行器状态是否一致。后续补测时，只需要按表格记录次数、典型耗时、异常情况和截图即可。",
        "样机测试不追求实验室认证级精度，而追求比赛演示中必须成立的工程指标：页面切换不丢状态，热点网络下Web可访问，语音任务结束后人脸识别能恢复流畅，K230巡检图像能稳定显示，S3预热假数据不会触发误报警，日报正文能体现当天真实事件。"
    ])

    h = find_para(doc, "测试与验证")
    add_table_after(doc, h, [
        ["测试维度", "建议样本", "记录指标", "合格判定"],
        ["语音智能体", "唤醒20次，方波/555/LED/PWM各2轮追问", "唤醒成功率、ASR纠错、首句响应、TTS术语读法", "能无接触进入聆听，回答围绕实验任务且可连续追问"],
        ["环境与基线", "预热期、稳定期、扰动期各10分钟", "温湿度、烟雾、CO2/TVOC、基线均值、z-score", "预热期不上报高风险，稳定后偏移解释与现场一致"],
        ["视觉巡检", "正常、光线暗、桌面杂乱、疑似烟雾图片各3次", "JPEG大小、Web显示、VLM等级、建议动作", "图片可见，低置信度能提示补拍，高风险能形成推送/日报证据"],
        ["身份准入", "注册用户、陌生人、无人脸各10次", "检测框、相似度、用户数、门禁模拟状态", "本地识别结果和状态栏实时一致"],
        ["闭环处置", "风扇、蜂鸣器、SG90舵机、日报推送各5次", "动作状态、Web刷新、手机消息、SD记录", "动作、显示、推送、日报四者一致"],
    ], widths=[1.25, 1.8, 2.25, 2.2])

    replace_references(doc)

    for p in doc.paragraphs:
        for r in p.runs:
            if p.style.name.startswith("Heading"):
                set_run_font(r, bold=True, color="1F4E79")
            else:
                set_run_font(r, 10.5)

    doc.save(OUT)
    print(OUT)


if __name__ == "__main__":
    main()
