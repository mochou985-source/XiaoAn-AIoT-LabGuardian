# 安全优先的LVGL界面

1024×600横屏，项目现有LVGL 9.5、中文16/20像素字体、MIPI显示与GT911初始化均保留。沿用已有硬件和摄像头通路；样式采用中性色表面、清楚的边界和按状态使用的危险色。shadcn仅作为信息层级与组件状态参考，没有引入React或网页运行时。

默认显示安全总览：当前风险、风险来源、各通道数据及更新时间、Maix接入状态、待处置事件和下一步动作。缺测/过期显示“--”及未知，不能显示正常。首次出现锁存危险自动返回安全页并关闭普通详情窗口。实验指导与P4本地画面为独立次级页，普通对话不使用危险红色。

## 新接口

- `ui_manager_update_safety(const ui_safety_snapshot_t*)`：复制定长快照，可由监测任务调用；安全数据由独立LVGL定时器每250ms刷新，不依赖处理语音的`ui_manager_tick()`。显示实际接收帧数、样本年龄及预热进度；S3按2秒采样上报，不将屏幕刷新频率冒充采样频率。
- `ui_manager_set_safety_action_callback(void (*cb)(bool reset))`：`reset=false`仅确认事件，`reset=true`请求恢复后复位。UI不自行清除锁存；复位按钮必须同时满足`critical_latched/recovery_ready/acknowledged`。
- `ui_manager_set_voice_phase(phase, detail)`：待命、监听、识别、思考、播报、取消、故障。忙碌时禁用新录音；取消按钮调用原取消回调。
- `ui_manager_select_page(0/1/2)`：安全总览/实验指导/P4现场画面。

监测任务应填入传感在线状态、分通道有效性、数据年龄、有效期、锁存及恢复状态；风险判定由监测模块负责。UI在收到快照后仍累计年龄，防止上层停止更新后旧值永久保持正常。UI不会把eCO2作为真实CO2测量，也不会显示未经标定的事故概率。原型阈值未标定提示由`thresholds_calibrated`控制。

## 原API兼容

保留原公开签名、语音回调、对话、相机预览、人脸注册/识别窗口、风险/巡检/日报/处置状态接口。旧`void*`仪表接口没有可信结构定义，保持不解引用；主程序应改接typed快照。`BTN_START_PATROL`、`BTN_INSPECTION`、`BTN_RESPONSE_CENTER`、`BTN_BRIEFING`、`BTN_WEB_CONSOLE`、`BTN_FACE_ID`交给原按钮回调，由主程序完成业务。未安装回调时提示未接入，不模拟成功。

已使用真实项目编译参数进行语法验证，新增固定中文文案全部在项目现有字体子集中。动态模型/语音文本仍应遵守产品字库范围。触摸和显示布局需上板复核；未运行烧录。
