$ErrorActionPreference = 'Stop'

$source = 'C:\Users\1\Desktop\小安实验智护系统_视频汇报模板.pptx'
$target = 'C:\Users\1\Desktop\小安实验智护系统_视频汇报模板_技术架构增强版.pptx'
$media = 'E:\Data\baidu\视频\语音对话页面.jpg'
$webImage = 'E:\Data\baidu\视频\web端界面3（巡检图像）.jpg'
$dailyImage = 'E:\Data\baidu\视频\日报手机推送.jpg'
$strangerImage = 'E:\Data\baidu\视频\陌生人手机推送告警.jpg'
$preview = 'C:\Users\1\Desktop\ESP\labguardian_p4\.contest_video\enhanced_ppt_preview'
New-Item -ItemType Directory -Force -Path $preview | Out-Null

$msoFalse = 0; $msoTrue = -1
$ppLayoutBlank = 12
$msoShapeRectangle = 1; $msoShapeRoundedRectangle = 5
$msoTextOrientationHorizontal = 1
$ppSaveAsOpenXMLPresentation = 24

function C([int]$r,[int]$g,[int]$b) { return $r + 256*$g + 65536*$b }
function Add-Rect($slide, $x, $y, $w, $h, $rgb, [bool]$round=$false) {
  $kind = if($round) { $msoShapeRoundedRectangle } else { $msoShapeRectangle }
  $s = $slide.Shapes.AddShape($kind, $x, $y, $w, $h)
  $s.Fill.ForeColor.RGB = $rgb; $s.Line.Visible = $msoFalse
  return $s
}
function Add-Text($slide, [string]$text, $x, $y, $w, $h, $size, $rgb, [bool]$bold=$false, $align=1) {
  $s = $slide.Shapes.AddTextbox($msoTextOrientationHorizontal, $x, $y, $w, $h)
  $s.TextFrame.TextRange.Text = $text
  $s.TextFrame.MarginLeft = 0; $s.TextFrame.MarginRight = 0; $s.TextFrame.MarginTop = 0; $s.TextFrame.MarginBottom = 0
  $s.TextFrame.TextRange.Font.NameFarEast = '微软雅黑'; $s.TextFrame.TextRange.Font.Name = 'Microsoft YaHei'
  $s.TextFrame.TextRange.Font.Size = $size; $s.TextFrame.TextRange.Font.Bold = if($bold){$msoTrue}else{$msoFalse}
  $s.TextFrame.TextRange.Font.Color.RGB = $rgb; $s.TextFrame.TextRange.ParagraphFormat.Alignment = $align
  return $s
}
function Add-Step($slide, [string]$tag, [string]$title, [string]$body, $x) {
  Add-Rect $slide $x 390 312 248 (C 224 234 243) $true | Out-Null
  Add-Rect $slide ($x+2) 392 308 244 (C 255 255 255) $true | Out-Null
  Add-Rect $slide ($x+22) 414 76 38 (C 0 123 220) $true | Out-Null
  Add-Text $slide $tag ($x+22) 424 76 22 16 (C 255 255 255) $true 2 | Out-Null
  Add-Text $slide $title ($x+22) 472 270 32 22 (C 26 55 86) $true | Out-Null
  Add-Text $slide $body ($x+22) 518 264 96 16 (C 72 93 115) | Out-Null
}

$pp = New-Object -ComObject PowerPoint.Application
$pp.Visible = -1
$pres = $pp.Presentations.Open($source, $msoFalse, $msoFalse, $msoFalse)

# Insert immediately after the user's overview page (old page 6).
$slide = $pres.Slides.Add(7, $ppLayoutBlank)
Add-Rect $slide 0 0 1920 1080 (C 248 250 253) | Out-Null
Add-Rect $slide 0 0 1920 14 (C 0 146 214) | Out-Null
Add-Rect $slide 104 70 280 46 (C 0 105 216) $true | Out-Null
Add-Text $slide '语音技术链路' 127 80 230 25 18 (C 255 255 255) $true | Out-Null
Add-Text $slide '端侧唤醒、云端理解与本地播报分层完成' 104 155 1500 65 40 (C 24 44 70) $true | Out-Null
Add-Text $slide '离线唤醒不依赖网络；只有完整语句才进入云端识别与智能体编排。' 106 240 1580 40 22 (C 78 98 120) | Out-Null
Add-Rect $slide 106 311 1520 3 (C 0 188 255) | Out-Null
Add-Text $slide '07' 1680 80 110 45 22 (C 0 121 182) $true 3 | Out-Null

Add-Rect $slide 104 375 510 255 (C 224 234 243) $true | Out-Null
Add-Rect $slide 106 377 506 251 (C 255 255 255) $true | Out-Null
Add-Rect $slide 132 401 80 44 (C 0 123 220) $true | Out-Null
Add-Text $slide '01' 132 412 80 22 20 (C 255 255 255) $true 2 | Out-Null
Add-Text $slide '端侧唤醒与 VAD' 236 403 340 38 30 (C 26 55 86) $true | Out-Null
Add-Text $slide 'ES8311 经 I2S 采音，16 kHz、16 bit；WakeNet 识别“你好小安”，VAD 根据停顿自动结束录音，单次最长 20 秒。' 132 465 440 125 23 (C 72 93 115) | Out-Null

Add-Rect $slide 705 375 510 255 (C 224 234 243) $true | Out-Null
Add-Rect $slide 707 377 506 251 (C 255 255 255) $true | Out-Null
Add-Rect $slide 733 401 80 44 (C 0 123 220) $true | Out-Null
Add-Text $slide '02' 733 412 80 22 20 (C 255 255 255) $true 2 | Out-Null
Add-Text $slide '百度短语音 ASR' 837 403 340 38 30 (C 26 55 86) $true | Out-Null
Add-Text $slide '单声道 PCM 通过 HTTPS 送入百度短语音识别；OAuth access token 缓存 24 小时，并在到期前提前刷新。' 733 465 440 125 23 (C 72 93 115) | Out-Null

Add-Rect $slide 1305 375 510 255 (C 224 234 243) $true | Out-Null
Add-Rect $slide 1307 377 506 251 (C 255 255 255) $true | Out-Null
Add-Rect $slide 1333 401 80 44 (C 0 123 220) $true | Out-Null
Add-Text $slide '03' 1333 412 80 22 20 (C 255 255 255) $true 2 | Out-Null
Add-Text $slide '豆包 Agent 编排' 1437 403 340 38 30 (C 26 55 86) $true | Out-Null
Add-Text $slide 'doubao-seed-1.6 结合系统提示词、实验知识卡片与上下文；最多进行 3 轮工具调用，拆解并执行任务。' 1333 465 440 125 23 (C 72 93 115) | Out-Null

Add-Rect $slide 104 690 1710 230 (C 224 237 247) $true | Out-Null
Add-Rect $slide 106 692 1706 226 (C 255 255 255) $true | Out-Null
Add-Rect $slide 136 721 80 44 (C 0 123 220) $true | Out-Null
Add-Text $slide '04' 136 732 80 22 20 (C 255 255 255) $true 2 | Out-Null
Add-Text $slide 'SYN6988 本地播报与模型时效守护' 244 721 1100 40 30 (C 26 55 86) $true | Out-Null
Add-Text $slide 'SYN6988 通过 UART1 以 UTF-16LE 播报，并对 TTL、PWM、LED 等术语作读音修正；视觉巡检与风险摘要调用 doubao-1.5-vision-pro。K230 图像在 P4 缓存 25 秒，视觉证据有效 120 秒；云端 ASR、视觉、日报任务运行时，P4 暂停 Web/MQTT 高内存连接，避免 TLS 与人脸管线抢占内存。' 136 782 1630 90 23 (C 72 93 115) | Out-Null

# Replace the former "next, watch the demo" page with an actual delivery page.
# At this point the inserted voice page makes the old page 9 become slide 10.
$slide = $pres.Slides.Item(10)
for($i=$slide.Shapes.Count; $i -ge 1; $i--) { $slide.Shapes.Item($i).Delete() }
Add-Rect $slide 0 0 1920 1080 (C 248 250 253) | Out-Null
Add-Rect $slide 0 0 1920 14 (C 0 146 214) | Out-Null
Add-Rect $slide 104 70 332 46 (C 0 105 216) $true | Out-Null
Add-Text $slide '远程查看与消息闭环' 127 80 280 25 18 (C 255 255 255) $true | Out-Null
Add-Text $slide 'Web 后台与手机推送：让现场事件可查看、可追溯、不过度打扰' 104 155 1640 65 40 (C 24 44 70) $true | Out-Null
Add-Text $slide '局域网扫码查看最新状态；日报和高价值异常按策略推送到手机，形成实验前后可追溯的安全记录。' 106 240 1660 40 22 (C 78 98 120) | Out-Null
Add-Rect $slide 106 311 1710 3 (C 0 188 255) | Out-Null
Add-Text $slide '10' 1680 80 110 45 22 (C 0 121 182) $true 3 | Out-Null

Add-Rect $slide 104 365 680 600 (C 224 234 243) $true | Out-Null
Add-Rect $slide 106 367 676 596 (C 255 255 255) $true | Out-Null
Add-Rect $slide 132 392 80 44 (C 0 123 220) $true | Out-Null
Add-Text $slide '01' 132 403 80 22 20 (C 255 255 255) $true 2 | Out-Null
Add-Text $slide '局域网 Web 后台' 236 394 400 38 30 (C 26 55 86) $true | Out-Null
Add-Text $slide '手机扫码进入 P4 本地页面，查看风险指数、环境状态、最新巡检图像与处置入口。' 132 454 590 58 23 (C 72 93 115) | Out-Null
if(Test-Path -LiteralPath $webImage) { $slide.Shapes.AddPicture($webImage, $msoFalse, $msoTrue, 137, 542, 610, 291) | Out-Null }

Add-Rect $slide 836 365 980 600 (C 224 234 243) $true | Out-Null
Add-Rect $slide 838 367 976 596 (C 255 255 255) $true | Out-Null
Add-Rect $slide 866 392 80 44 (C 0 123 220) $true | Out-Null
Add-Text $slide '02' 866 403 80 22 20 (C 255 255 255) $true 2 | Out-Null
Add-Text $slide '安全日报与异常推送' 970 394 600 38 30 (C 26 55 86) $true | Out-Null
Add-Text $slide '日报汇总环境、巡检、处置和待跟进事项；陌生人或高风险事件附带原因与建议。系统采用冷却与合并策略，避免无意义的频繁提醒。' 866 454 820 72 23 (C 72 93 115) | Out-Null
# Long portrait push screenshots need their own pages to stay readable.
$dailySlide = $pres.Slides.Add(11, $ppLayoutBlank)
Add-Rect $dailySlide 0 0 1920 1080 (C 248 250 253) | Out-Null
Add-Rect $dailySlide 0 0 1920 14 (C 0 146 214) | Out-Null
Add-Rect $dailySlide 104 70 312 46 (C 0 105 216) $true | Out-Null
Add-Text $dailySlide '手机安全日报' 127 80 260 25 18 (C 255 255 255) $true | Out-Null
Add-Text $dailySlide '一份日报，把需要跟进的实验室状态讲清楚' 104 155 980 105 40 (C 24 44 70) $true | Out-Null
Add-Text $dailySlide '日报按周期汇总环境趋势、巡检结论、已执行处置和待跟进事项；手机端查看时无需进入复杂后台。' 106 292 940 78 23 (C 78 98 120) | Out-Null
Add-Rect $dailySlide 106 410 940 3 (C 0 188 255) | Out-Null
Add-Text $dailySlide '手机端只呈现需要跟进的结论，让教师能够在离开实验室后仍掌握当天的安全状态。' 106 470 900 92 27 (C 0 105 216) $true | Out-Null
Add-Text $dailySlide '11' 1680 80 110 45 22 (C 0 121 182) $true 3 | Out-Null
if(Test-Path -LiteralPath $dailyImage) { $dailySlide.Shapes.AddPicture($dailyImage, $msoFalse, $msoTrue, 1210, 100, 430, 960) | Out-Null }

$alertSlide = $pres.Slides.Add(12, $ppLayoutBlank)
Add-Rect $alertSlide 0 0 1920 1080 (C 248 250 253) | Out-Null
Add-Rect $alertSlide 0 0 1920 14 (C 0 146 214) | Out-Null
Add-Rect $alertSlide 104 70 350 46 (C 0 105 216) $true | Out-Null
Add-Text $alertSlide '高价值异常推送' 127 80 300 25 18 (C 255 255 255) $true | Out-Null
Add-Text $alertSlide '异常推送：带原因与建议的处置提醒' 104 155 980 60 40 (C 24 44 70) $true | Out-Null
Add-Text $alertSlide '陌生人或高风险事件触发后，消息包含事件类型、现场结论与处理建议；冷却与合并策略避免重复打扰。' 106 292 940 78 23 (C 78 98 120) | Out-Null
Add-Rect $alertSlide 106 410 940 3 (C 0 188 255) | Out-Null
Add-Text $alertSlide '推送不是替代人工判断，而是把需要复核的事件和下一步建议及时送到负责人手上。' 106 470 900 92 27 (C 0 105 216) $true | Out-Null
Add-Text $alertSlide '12' 1680 80 110 45 22 (C 0 121 182) $true 3 | Out-Null
if(Test-Path -LiteralPath $strangerImage) { $alertSlide.Shapes.AddPicture($strangerImage, $msoFalse, $msoTrue, 1210, 100, 430, 960) | Out-Null }

# Keep a single, clean push-evidence page: the screenshots are the visual proof.
for($i=$dailySlide.Shapes.Count; $i -ge 1; $i--) { $dailySlide.Shapes.Item($i).Delete() }
Add-Rect $dailySlide 0 0 1920 1080 (C 248 250 253) | Out-Null
if(Test-Path -LiteralPath $dailyImage) { $dailySlide.Shapes.AddPicture($dailyImage, $msoFalse, $msoTrue, 430, 90, 403, 900) | Out-Null }
if(Test-Path -LiteralPath $strangerImage) { $dailySlide.Shapes.AddPicture($strangerImage, $msoFalse, $msoTrue, 1087, 90, 403, 900) | Out-Null }
$alertSlide.Delete()

# Rebuild the closing page instead of deleting one element from a grouped template page.
$finalSlide = $pres.Slides.Item(12)
for($i=$finalSlide.Shapes.Count; $i -ge 1; $i--) { $finalSlide.Shapes.Item($i).Delete() }
Add-Rect $finalSlide 0 0 1920 1080 (C 248 250 253) | Out-Null
Add-Rect $finalSlide 0 0 1920 14 (C 0 146 214) | Out-Null
Add-Rect $finalSlide 104 70 396 72 (C 0 105 216) $true | Out-Null
Add-Text $finalSlide '整机总结' 126 84 320 42 36 (C 255 255 255) $true | Out-Null
Add-Text $finalSlide '12' 1680 80 110 45 22 (C 0 121 182) $true 3 | Out-Null
Add-Text $finalSlide '小安不是“会说话的报警器”，而是面向实验过程的智能陪伴与安全底座' 104 164 1680 62 40 (C 24 44 70) $true | Out-Null
Add-Text $finalSlide '听得懂实验目标，看得见现场状态，解释得清风险依据，并把处置结果留在可追溯的证据链里。' 106 238 1650 45 22 (C 78 98 120) | Out-Null
Add-Rect $finalSlide 106 329 1710 3 (C 0 188 255) | Out-Null

Add-Rect $finalSlide 104 380 510 315 (C 224 234 243) $true | Out-Null
Add-Rect $finalSlide 106 382 506 311 (C 255 255 255) $true | Out-Null
Add-Rect $finalSlide 132 406 80 44 (C 0 123 220) $true | Out-Null
Add-Text $finalSlide '01' 132 417 80 22 20 (C 255 255 255) $true 2 | Out-Null
Add-Text $finalSlide '对学生' 236 408 300 38 30 (C 26 55 86) $true | Out-Null
Add-Text $finalSlide '实验前给出准备建议；实验中支持自然语言追问；遇到不确定情况，提供清晰、可操作的下一步。' 132 470 430 135 23 (C 72 93 115) | Out-Null

Add-Rect $finalSlide 705 380 510 315 (C 224 234 243) $true | Out-Null
Add-Rect $finalSlide 707 382 506 311 (C 255 255 255) $true | Out-Null
Add-Rect $finalSlide 733 406 80 44 (C 0 123 220) $true | Out-Null
Add-Text $finalSlide '02' 733 417 80 22 20 (C 255 255 255) $true 2 | Out-Null
Add-Text $finalSlide '对教师与管理者' 837 408 380 38 30 (C 26 55 86) $true | Out-Null
Add-Text $finalSlide '通过中控、局域网 Web 与手机推送获取高价值事件和安全日报，无需全程盯守实验室。' 733 470 430 135 23 (C 72 93 115) | Out-Null

Add-Rect $finalSlide 1305 380 510 315 (C 224 234 243) $true | Out-Null
Add-Rect $finalSlide 1307 382 506 311 (C 255 255 255) $true | Out-Null
Add-Rect $finalSlide 1333 406 80 44 (C 0 123 220) $true | Out-Null
Add-Text $finalSlide '03' 1333 417 80 22 20 (C 255 255 255) $true 2 | Out-Null
Add-Text $finalSlide '对后续推广' 1437 408 300 38 30 (C 26 55 86) $true | Out-Null
Add-Text $finalSlide '实验知识卡片可持续扩展到电子、物理与化学基础实验；感知与视觉节点可按实验室规模扩容。' 1333 470 430 135 23 (C 72 93 115) | Out-Null

Add-Rect $finalSlide 104 780 1710 105 (C 224 237 247) $true | Out-Null
Add-Text $finalSlide '以实验指导为核心，以多源感知、视觉复核和闭环处置为支撑，构建真正可演示、可使用、可扩展的实验室智能体。' 150 812 1620 43 27 (C 0 92 164) $true 2 | Out-Null

if(Test-Path -LiteralPath $target) { Remove-Item -LiteralPath $target -Force }
$pres.SaveAs($target, $ppSaveAsOpenXMLPresentation)
$pres.Export($preview, 'PNG', 1920, 1080)
$pres.Close(); $pp.Quit()
[Runtime.InteropServices.Marshal]::ReleaseComObject($pres) | Out-Null
[Runtime.InteropServices.Marshal]::ReleaseComObject($pp) | Out-Null
Write-Output "PPT=$target"
Write-Output "PREVIEW=$preview"
