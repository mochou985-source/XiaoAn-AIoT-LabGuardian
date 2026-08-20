# LabGuardian LAN Gateway（第一阶段）

这是小安实验智护系统的**局域网私有服务骨架**。它只监听为实验提供真实价值的接口：本地知识检索、Qwen3-4B 非思考模式问答、会话审计、DOCX 实验报告。

它尚未提供用户账号、多个 P4 节点目录或设备控制代理；因此不能把它称作“已完成多节点私有平台”。P4 仍独立保留安全状态、人员准入和本地处置。

## 首次运行（推荐）

1. 将整个 `gateway` 文件夹复制到 `E:\Data\LabGuardianGateway\gateway`。
2. 双击 `setup_gateway.cmd`，等待提示“安装完成”。
3. 双击 `run_gateway.cmd`，浏览器打开 `http://127.0.0.1:8000/health`。

安装脚本将虚拟环境、pip 缓存、SQLite 数据和报告都放在 E 盘。

## 手动运行（Windows CMD）

在本目录运行：

```cmd
C:\Users\1\miniconda3\python.exe -m venv E:\Data\LabGuardianGateway\gateway\venv
E:\Data\LabGuardianGateway\gateway\venv\Scripts\python.exe -m pip install -r requirements.txt
set LABGUARDIAN_DATA_DIR=E:\Data\LabGuardianGateway\data
set LABGUARDIAN_KNOWLEDGE_DIR=E:\Data\LabGuardianGateway\knowledge
set LABGUARDIAN_REPORT_DIR=E:\Data\LabGuardianGateway\reports
set OLLAMA_MODEL=qwen3:4b
E:\Data\LabGuardianGateway\gateway\venv\Scripts\python.exe -m uvicorn app:app --host 0.0.0.0 --port 8000
```

在另一个终端验证：

```cmd
curl http://127.0.0.1:8000/health
```

网关调用 Ollama 的 `http://127.0.0.1:11434`，并在请求中传入 `think:false`。它只返回最终回答，绝不把模型推理草稿送到 Web 或语音播报。

## 复制知识库

将 P4 工程的 `sdcard_pack\LG\KB` 中三个 `.JL` 文件复制到 `E:\Data\LabGuardianGateway\knowledge`。在它们复制之前，网关仍可启动，但知识检索结果为空，不应被用作完整实验指导。
