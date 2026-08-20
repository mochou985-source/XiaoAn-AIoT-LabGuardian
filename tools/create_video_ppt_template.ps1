$ErrorActionPreference = 'Stop'

trap {
  $_ | Out-String | Set-Content -Encoding utf8 (Join-Path $PSScriptRoot '..\.contest_video\ppt_build_error.txt')
  throw
}

# Creates the editable landscape briefing deck used as the opening chapter of the contest video.
$root = 'C:\Users\1\Desktop\ESP\labguardian_p4'
$outDir = Join-Path $root '.contest_video'
$media = 'E:\Data\baidu\视频'
$pptPath = Join-Path $outDir '小安实验智护系统_视频汇报模板.pptx'
$pngDir = Join-Path $outDir 'v4_ppt_frames'
New-Item -ItemType Directory -Force -Path $outDir, $pngDir | Out-Null

$pp = New-Object -ComObject PowerPoint.Application
$pp.Visible = -1
$pres = $pp.Presentations.Add()
$pres.PageSetup.SlideWidth = 1920
$pres.PageSetup.SlideHeight = 1080

$msoFalse = 0; $msoTrue = -1
$ppLayoutBlank = 12
$msoShapeRectangle = 1; $msoShapeRoundedRectangle = 5; $msoShapeOval = 9
$msoTextOrientationHorizontal = 1
$ppSaveAsOpenXMLPresentation = 24

function C([int]$r,[int]$g,[int]$b) { return $r + 256*$g + 65536*$b }
function Add-Rect($slide, $x, $y, $w, $h, $rgb, [bool]$round=$false, $alpha=0) {
  $shapeType = if($round) { $msoShapeRoundedRectangle } else { $msoShapeRectangle }
  $s = $slide.Shapes.AddShape($shapeType, $x, $y, $w, $h)
  $s.Fill.ForeColor.RGB = $rgb; $s.Fill.Transparency = ($alpha / 100.0)
  $s.Line.Visible = $msoFalse
  return $s
}
function Add-Text($slide, [string]$text, $x, $y, $w, $h, $size, $rgb, [bool]$bold=$false, $align=1) {
  $s = $slide.Shapes.AddTextbox($msoTextOrientationHorizontal, $x, $y, $w, $h)
  $s.TextFrame.TextRange.Text = $text
  $s.TextFrame.MarginLeft = 0; $s.TextFrame.MarginRight = 0; $s.TextFrame.MarginTop = 0; $s.TextFrame.MarginBottom = 0
  $s.TextFrame.TextRange.Font.NameFarEast = '微软雅黑'
  $s.TextFrame.TextRange.Font.Name = 'Microsoft YaHei'
  $s.TextFrame.TextRange.Font.Size = $size
  $s.TextFrame.TextRange.Font.Bold = if($bold){$msoTrue}else{$msoFalse}
  $s.TextFrame.TextRange.Font.Color.RGB = $rgb
  $s.TextFrame.TextRange.ParagraphFormat.Alignment = $align
  return $s
}
function Add-Header($slide, [string]$section, [string]$title, [string]$sub, [int]$number) {
  Add-Rect $slide 0 0 1920 1080 (C 248 250 253) | Out-Null
  Add-Rect $slide 0 0 1920 14 (C 0 146 214) | Out-Null
  Add-Rect $slide 104 70 225 46 (C 0 104 214) $true | Out-Null
  Add-Text $slide $section 126 80 185 30 18 (C 255 255 255) $true | Out-Null
  Add-Text $slide $title 104 154 1330 70 39 (C 24 44 70) $true | Out-Null
  Add-Text $slide $sub 106 238 1330 45 21 (C 78 98 120) $false | Out-Null
  Add-Rect $slide 106 311 1520 3 (C 0 188 255) | Out-Null
  Add-Text $slide ('0{0}' -f $number) 1680 80 110 45 22 (C 0 121 182) $true 3 | Out-Null
}
function Add-Card($slide, [string]$head, [string]$body, $x, $y, $w, $h, $index) {
  Add-Rect $slide $x $y $w $h (C 229 237 244) $true | Out-Null
  Add-Rect $slide ($x+2) ($y+2) ($w-4) ($h-4) (C 255 255 255) $true | Out-Null
  Add-Rect $slide ($x+28) ($y+26) 54 54 (C 0 124 230) $true | Out-Null
  Add-Text $slide $index ($x+28) ($y+35) 54 30 20 (C 255 255 255) $true 2 | Out-Null
  Add-Text $slide $head ($x+102) ($y+28) ($w-130) 35 24 (C 25 51 79) $true | Out-Null
  Add-Text $slide $body ($x+102) ($y+76) ($w-135) ($h-94) 18 (C 69 88 109) $false | Out-Null
}
function Add-ImageFrame($slide, [string]$path, $x, $y, $w, $h, [string]$caption) {
  if(Test-Path -LiteralPath $path) {
    Add-Rect $slide ($x-9) ($y-9) ($w+18) ($h+18) (C 42 132 193) $true | Out-Null
    $slide.Shapes.AddPicture($path, $msoFalse, $msoTrue, $x, $y, $w, $h) | Out-Null
    Add-Rect $slide $x ($y+$h-46) $w 46 (C 18 60 98) $false | Out-Null
    Add-Text $slide $caption ($x+18) ($y+$h-35) ($w-36) 24 16 (C 235 247 255) $true | Out-Null
  }
}
function New-Slide { return $pres.Slides.Add($pres.Slides.Count + 1, $ppLayoutBlank) }

# 1 Title
$s = New-Slide
Add-Rect $s 0 0 1920 1080 (C 248 250 253) | Out-Null
Add-Rect $s 0 0 1920 14 (C 0 146 214) | Out-Null
Add-Rect $s 128 156 270 48 (C 0 105 216) $true | Out-Null
Add-Text $s '2026 全国大学生物联网设计竞赛' 151 168 235 24 15 (C 255 255 255) $true | Out-Null
Add-Text $s '小安实验智护系统' 126 270 1050 96 63 (C 22 47 76) $true | Out-Null
Add-Text $s '语音实验智能体 + AIoT 安全监管底座' 132 390 980 46 28 (C 0 122 185) | Out-Null
Add-Text $s '让实验指导、安全感知、现场巡检和处置联动在一套样机内闭环运行' 134 480 1050 42 22 (C 76 96 117) | Out-Null
Add-Rect $s 127 580 760 4 (C 0 188 255) | Out-Null
Add-Text $s 'ESP32-P4 中控  ·  ESP32-S3 感知执行  ·  K230 USB 巡检  ·  本地 Web 与手机推送' 132 620 1200 38 20 (C 76 96 117) | Out-Null
Add-ImageFrame $s (Join-Path $media '首页.jpg') 1220 160 550 620 '7 英寸触控中控界面' 

# 2 System structure
$s = New-Slide; Add-Header $s '整体架构' '一套中控，把“实验过程”与“安全过程”放在同一条链路上' 'P4 统一调度，S3 采集与执行，K230 提供巡检视觉，云端负责复杂语义复核。' 2
Add-Card $s '实验交互层' '“你好，小安”唤醒后，学生直接描述实验目标。系统将实验意图、实时环境与知识卡片组合为可追问的指导。' 105 375 500 250 '01'
Add-Card $s '边缘感知层' '温湿度、烟雾、空气质量、门磁等数据先在 S3 端完成预热、滤波和动态基线计算，再发送给 P4。' 710 375 500 250 '02'
Add-Card $s '视觉与服务层' 'P4 摄像头负责本地人脸准入；K230 用 USB 上传巡检图像；视觉大模型仅在需要语义复核时参与。' 1315 375 500 250 '03'
Add-Text $s '设计重点：把安全提醒变成“帮助完成实验”的过程能力，而不是孤立的报警页面。' 105 735 1600 46 26 (C 27 72 106) $true 2 | Out-Null

# 3 Hardware/data link
$s = New-Slide; Add-Header $s '硬件与通信' 'P4 是调度中心，三个节点各自做擅长的事' '不让一个主控同时承担全部计算：感知前处理下沉，视觉采集独立，交互集中呈现。' 3
Add-Card $s 'ESP32-P4 中控' 'LVGL 触控界面、语音任务编排、人脸准入、风险呈现、Web 服务、手机推送与大模型请求。' 105 365 510 255 'P4'
Add-Card $s 'ESP32-S3 传感/执行节点' '串口向 P4 上报已处理的环境数据；接收风扇、蜂鸣器、SG90 门禁模拟器等明确控制命令。' 705 365 510 255 'S3'
Add-Card $s 'K230 巡检视觉节点' '保留本地屏幕预览，经 USB CDC 持续上传压缩巡检帧。P4 缓存图像并供 Web 与视觉复核使用。' 1305 365 510 255 'K230'
Add-Text $s '数据方向： S3 → P4（环境证据）   |   K230 → P4（巡检图像）   |   P4 → Web/手机（状态与事件）' 125 730 1670 42 23 (C 0 110 170) $true 2 | Out-Null

# 4 Adaptive baseline
$s = New-Slide; Add-Header $s '自适应基线' '不把“固定阈值”当作唯一判断依据' '不同实验室、不同时间段的正常值不同；系统先学习当前实验环境，再判断偏离是否有意义。' 4
Add-Card $s '预热与可信数据' '传感器刚开机的波动不参与风险计算。S3 在稳定期后才开始建立温湿度、烟雾、空气质量的参考范围。' 105 365 510 260 '01'
Add-Card $s '滤波与缓变更新' '对连续采样进行平滑，避免手触、风口、瞬时干扰造成尖峰误报；正常且稳定时，基线缓慢跟随环境变化。' 705 365 510 260 '02'
Add-Card $s '偏离而非绝对数值' '风险页面展示当前读数相对基线的偏离状态。单项异常先提示复核，多项共同偏离时再提升处置等级。' 1305 365 510 260 '03'
Add-ImageFrame $s (Join-Path $media '风险大脑界面.jpg') 580 735 760 220 '风险大脑：将当前状态与融合结论集中显示'

# 5 DS fusion
$s = New-Slide; Add-Header $s 'D-S 证据融合' '让多路信息“彼此佐证”，再决定风险等级' '目的不是简单平均，而是区分支持、反对与不确定，避免单个传感器漂移主导结果。' 5
Add-Card $s '证据输入' '环境偏离、烟雾变化、门磁状态、视觉巡检结果等分别形成独立证据；每路证据都附带当前可信度。' 105 365 510 260 '01'
Add-Card $s '一致性融合' '当多路证据共同支持风险时，融合结果提高；当证据冲突时，系统保留“不确定”，优先发起复核而非强行报警。' 705 365 510 260 '02'
Add-Card $s '分级处置' '低风险：屏幕提示与记录；中风险：建议通风、巡检与推送；高风险：蜂鸣器、语音提醒和处置入口联动。' 1305 365 510 260 '03'
Add-Text $s '评委可理解的核心：一项传感器“说有问题”不等于立刻报警；多项证据相互印证，才提高结论可信度。' 115 730 1690 46 25 (C 27 72 106) $true 2 | Out-Null

# 6 Voice agent
$s = New-Slide; Add-Header $s '语音实验智能体' '小安的价值，是在实验过程中给出能执行、能追问的帮助' '它既能处理实验知识问答，也能把多任务拆解为系统动作；安全控制保持明确边界。' 6
Add-ImageFrame $s (Join-Path $media '语音对话页面.jpg') 110 355 605 465 '语音对话与任务状态反馈'
Add-Card $s '无接触交互' '唤醒词“你好，小安”后进入任务窗口。用户无需逐项点按，可一次性表达多个需求，屏幕同步显示关键结果。' 800 360 900 170 '01'
Add-Card $s '实验指导能力' '围绕 555 定时器方波、RC 滤波、信号发生器等基础实验，给出模块划分、参数计算、接线检查与连续追问建议。' 800 555 900 170 '02'
Add-Card $s '安全边界' '语音可以发起通风、巡检、播报、生成日报等低风险辅助任务；门禁准入仍由 P4 本地人脸识别和处置中心控制。' 800 750 900 170 '03'

# 7 Face
$s = New-Slide; Add-Header $s 'P4 本地人脸准入' '人脸识别只由 P4 摄像头完成，不与 K230 巡检混用' '将身份准入与场景巡检拆开，既保证实时性，也使两套视觉任务职责清晰。' 7
Add-Card $s '采集与预览' 'P4 的 MIPI CSI 摄像头在独立页面提供实时预览；检测框随画面更新，避免把巡检链路引入身份识别。' 105 375 510 240 '01'
Add-Card $s '端侧比对' '注册特征保存在本地。检测到人脸后完成特征匹配，识别结果直接驱动“已授权 / 陌生人 / 未检测到人脸”状态。' 705 375 510 240 '02'
Add-Card $s '可追溯事件' '授权通行、陌生人告警和自动回锁都会进入事件记录；手机推送只在有意义事件发生时发送，避免频繁打扰。' 1305 375 510 240 '03'

# 8 K230
$s = New-Slide; Add-Header $s 'K230 巡检与视觉复核' '持续预览不受影响，P4 在需要时获取巡检图像' 'K230 不承担人脸准入；它是独立的现场视觉节点，为实验台杂乱、可见异常等问题提供证据。' 8
Add-ImageFrame $s (Join-Path $media 'web端界面3（巡检图像）.jpg') 104 360 720 465 'K230 图像经 USB 缓存后同步到 Web'
Add-Card $s 'USB 图像链路' 'K230 以 USB CDC 上报压缩图像。P4 接收后缓存最新帧，Web 后台读取同一份证据，不重复取图。' 910 365 800 180 '01'
Add-Card $s '事件触发与定时巡检' '定时图像用于日常复核；发现摆放杂乱或其他不确定画面时，P4 可请求视觉大模型输出文字化巡检结论。' 910 575 800 180 '02'
Add-Card $s '结果落地' '巡检结论进入安全简报与证据记录，并在需要时生成手机推送。图像只是证据，最终页面给出可理解的建议。' 910 785 800 145 '03'

# 9 Demo map
$s = New-Slide; Add-Header $s '演示链路' '接下来以真实样机片段逐项验证系统能力' '所有演示均以产品使用者视角呈现：先说明功能，再保留现场原声展示操作过程。' 9
Add-Card $s '实验指导' '555 方波实验：目标频率、元件参数、搭建结构、调试建议与连续追问。' 105 375 510 200 '01'
Add-Card $s '语音多任务' '一次性下达通风、播报环境、开始巡检、生成日报等任务，系统拆解并执行。' 705 375 510 200 '02'
Add-Card $s '身份与巡检' '本地人脸注册准入；K230 现场巡检并将证据显示到 Web 后台。' 1305 375 510 200 '03'
Add-Card $s '远程可见与闭环' '扫码进入局域网后台，查看最新巡检图、风险状态、事件和手机推送结果。' 405 640 1110 190 '04'

# 10 Closing
$s = New-Slide; Add-Header $s '作品结论' '小安不是“会说话的报警器”，而是面向实验过程的智能陪伴与安全底座' '听得懂实验目标，看得见现场状态，解释得清风险依据，并把处置结果留在可追溯的证据链里。' 10
Add-Card $s '对学生' '实验前有准备建议，实验中可自然语言追问，遇到不确定情况能获得清晰、可操作的下一步。' 105 370 510 245 '01'
Add-Card $s '对教师与管理者' '通过中控、Web 和手机推送获得高价值事件与安全日报，不需要全天盯着传感器数值。' 705 370 510 245 '02'
Add-Card $s '对后续扩展' '知识卡片可加入更多电子、物理、化学基础实验；感知与视觉节点可按实验室规模拓展。' 1305 370 510 245 '03'
Add-Text $s '以下进入样机实拍演示' 104 760 1710 60 34 (C 27 72 106) $true 2 | Out-Null

if(Test-Path -LiteralPath $pptPath) { Remove-Item -LiteralPath $pptPath -Force }
$pres.SaveAs($pptPath, $ppSaveAsOpenXMLPresentation)
$pres.Export($pngDir, 'PNG', 1920, 1080)
$pres.Close(); $pp.Quit()
[Runtime.InteropServices.Marshal]::ReleaseComObject($pres) | Out-Null
[Runtime.InteropServices.Marshal]::ReleaseComObject($pp) | Out-Null
Write-Output "PPT=$pptPath"
Write-Output "FRAMES=$pngDir"
