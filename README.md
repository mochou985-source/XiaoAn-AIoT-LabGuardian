# 小安 AIoT 实验智护系统

> **语音实验智能体 + AIoT 安全监管底座** · 2026 年全国大学生物联网设计竞赛（乐鑫赛道）

以 ESP32-P4 为主控的实验室值守终端——既能"听懂、看懂、说清"，又能陪学生做实验、保实验室安全、留过程记录，让"实验指导、安全判断、过程记录"在同一个现场闭环里运行。

---

## 项目简介

- **实验指导**：语音唤醒「你好小安」→ 自然语言问答 → 本地知识卡片检索 + 大模型组织回答 → 屏幕提示 + 语音播报
- **安全监管**：多源传感 + 视觉巡检 → 自适应基线 + D-S 证据融合 → 可解释告警 → 执行器联动 + 手机推送
- **过程记录**：按步记录 → 自动计算（如单摆周期/g 值/误差）→ 报告归档（Word/PDF）+ 安全日报

## 系统架构（端云协同五层）

| 层 | 组成 | 职责 |
|---|---|---|
| 感知层 | ESP32-S3 传感节点（DHT22/SGP30/MQ-2）、P4 摄像头、K230 视觉巡检 | 环境/图像采集与本地预处理 |
| 传输层 | S3→P4 UART、K230→P4 USB、P4↔云 Wi-Fi 6 / MQTT / HTTP、局域网 Web | 数据汇聚与指令回传 |
| 边缘智能层 | ESP32-P4（语音智能体、D-S 融合、状态机、人脸识别、Web 服务） | 中控与决策 |
| 应用层 | 7 寸 LVGL 触摸屏、SYN6988 语音、Web 后台、手机推送 | 学生端 / 教师端交互 |
| 云端能力层 | 豆包 LLM/VLM、私有 Qwen（局域网网关） | 复杂语义与视觉复核 |

## 核心创新

1. **现场实验智能体「小安」**：65+ 张本地实验知识卡片（RAG），支持工具调用（查环境 / 触发巡检 / 生成日报）与多轮上下文追问。
2. **自适应基线 + D-S 多源证据融合**：固定阈值守安全底线，Welford 在线基线持续学习实验室背景值压误报；传感 / 基线 / 视觉三路证据按可靠度（0.85 / 0.75 / 0.70）做 Dempster-Shafer 融合，冲突时退回「未知」并提示人工复核，输出可解释结论。
3. **多端协作 Web 后台**：学生端选实验、按步记录、自动计算、生成报告；教师端统一管理多节点、查看批注；后台集成知识检索与私有 Qwen 问答。

## 硬件清单（约 900 元 / 套）

| 模块 | 型号 | 用途 |
|---|---|---|
| 主控 | ESP32-P4-Function-EV-Board + 7 寸触摸屏 | 中控、LVGL、Web/推送 |
| 传感节点 | ESP32-S3 + DHT22 / SGP30 / MQ-2 | 环境采集与预处理 |
| 视觉节点 | 庐山派 K230-CanMV + GC2093 摄像头 | USB 视觉巡检 |
| 语音 | SYN6988 + I2S 麦克风 | 离线唤醒 / 播报 / ASR 采集 |
| 执行器 | 小风扇、蜂鸣器、SG90 舵机 | 通风 / 报警 / 门禁模拟 |
| 联网 | 板载 ESP32-C6（Wi-Fi 6 + BLE 5） | 局域网 / 云端通信 |

## 目录结构

```
├── main/                    # ESP32-P4 固件入口（main.c）
├── components/              # 自定义组件（22 个）
│   ├── safety_engine/       #   自适应基线 + D-S 证据融合 + 状态机
│   ├── decision_engine/     #   控制状态机
│   ├── llm_client/          #   豆包 LLM / VLM 调用 + 语音 Agent
│   ├── audio_manager/       #   唤醒 / ASR / TTS 语音链路
│   ├── vision_manager/      #   视觉巡检调度
│   ├── face_recognizer/     #   本地人脸识别
│   ├── comm_manager/        #   WiFi / MQTT / 网络
│   ├── push_client/         #   手机推送
│   ├── storage_manager/     #   SD 卡实验记录
│   ├── actuator_manager/    #   执行器联动
│   └── project_config/      #   统一配置（含密钥模板）
├── gateway/                 # 局域网网关（FastAPI + 私有 Qwen + 报告生成）
├── web_console/             # Web 前端（学生端 / 教师端）
├── web_console_public/      # Web 前端（公开入口）
├── k230_patrol.py           # K230 视觉巡检脚本（CanMV）
├── tools/                   # 构建 / 文档脚本
├── doc_work/                # 设计文档（.docx）
└── CMakeLists.txt           # ESP-IDF 工程入口
```

## 编译与运行

### 1. 固件（ESP32-P4，ESP-IDF）

```bash
# 需要 ESP-IDF v5.x 环境
idf.py set-target esp32p4
idf.py build
idf.py -p <PORT> flash monitor
```

第三方库（esp-dl / esp-who）体积较大，未随仓库提交，请从乐鑫官方仓库获取后放入 `components/`。

### 2. 局域网网关（私有 Qwen）

```bash
cd gateway
pip install -r requirements.txt
# 需先启动 Ollama 并拉取模型（qwen2.5:3b / qwen3:4b）
uvicorn app:app --host 0.0.0.0 --port 8000
```

### 3. K230 视觉节点

将 `k230_patrol.py` 烧录为 K230 的 `/sdcard/main.py`（CanMV），通过 USB CDC 向 P4 上报巡检 JPEG。

## 配置密钥（重要）

所有密钥集中在 `components/project_config/include/project_config.h`（**已加入 .gitignore，不会提交**）。

```bash
# 复制示例配置并填入你自己的密钥
cp components/project_config/include/project_config.h.example \
   components/project_config/include/project_config.h
```

需要填写：WiFi SSID/密码、豆包（火山引擎 Ark）API Key、Server酱 SendKey、局域网 IP 等。

## 许可证

本项目为竞赛作品，代码与文档仅用于赛事展示与学习交流。
