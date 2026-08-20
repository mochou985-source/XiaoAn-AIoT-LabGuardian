# 小安实验智护 Web 工作台

本目录是 React/Vite 产品前端。`npm run build` 除生成本地预览用的 `dist` 外，还会把固定名 JS/CSS 以 gzip 形式写入 `../components/cam_web/web_assets`，供 P4 固件按需嵌入；若这些资源不存在，P4 会继续提供原有轻量后备页。

- 学生实验工作台：模板、自定义实验、步骤、数据记录、知识依据与实验报告。
- 教师管理员台：风险证据、K230 巡检证据、处置流程、账号管理、报告审核与多节点入口。
- P4 联动：轮询 `/api/status`、显示 `/api/patrol.jpg`，并兼容当前 `/api/action?cmd=...`。
- 系统接入：P4 实际 IP、局域网二维码、Web 账号与 P4 本地人脸准入分工。
- 私有化网关：为流式 ASR、实验 Agent、RAG 和流式 TTS 预留清晰的状态与接口位置。
- 知识库：构建时直接读取 `../sdcard_pack/LG/KB/*.JL`，当前为 32 张已发布 SD 卡片和 1 张明确标注的教师草稿。

## 本地运行

```powershell
cd C:\Users\1\Desktop\ESP\labguardian_p4\web_console
npm run dev
```

生产构建与本地预览：

```powershell
npm run build
npm run preview
```

构建后 P4 资源为 `/app.js`、`/app.css`，HTTP 响应带 `Content-Encoding: gzip`。ESP-IDF 不嵌入约 900 KB 的未压缩 JS；`components/cam_web/web_assets/manifest.json` 记录压缩前后大小与哈希。Web 构建不会编译或烧录 P4 固件。

请在 ESP-IDF 的 CMake 配置/构建之前先运行一次 `npm run build`。如果固件曾在资源缺失时配置过，需要让 CMake 重新配置后才会从轻量后备页切换到完整工作台。

## 数据模式

- 页面由 P4 自身托管时，默认使用同源 P4 API。
- 在电脑本地预览时，先在“系统连接 → 连接与二维码”填写 P4 实际局域网地址。
- 未连接 P4 时，环境、基线、风险和执行器状态一律为“未获取”，不生成模拟现场数值。
- 未连接示波器时，波形页只显示明确标注的界面示例，不计入正式数据和实验报告。

## 报告与身份

- 实验报告直接通过浏览器打印为 PDF；JSON 只是原始数据备份。
- 学生与教师管理员有独立工作区：学生账号固定一台 P4，教师即管理员并预留多节点范围。当前本地账号与短时 PIN 只用于单机原型演示；正式教师鉴权、节点目录和物理控制必须由局域网服务端验证，不能只依赖浏览器状态。

## 当前边界

现有固件 API 还没有实验会话、历史事件、报告、知识检索命中、基线控制、融合未知度/冲突度和执行器物理回执。界面已经为这些能力预留位置，但正式接入前不会把它们显示成已实现。

验收记录见 [design-qa.md](./design-qa.md)。
