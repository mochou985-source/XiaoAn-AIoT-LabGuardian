# LabGuardian 服务平台

FastAPI 服务集成账号、知识检索、实验指导、报告、P4 状态聚合、安全事件记录、Maix WiFi 视频和豆包视觉分析。

- 启动和依赖：[完整部署说明](../docs/LAN_GATEWAY_DEPLOYMENT.md)。
- 视频源注册、模型配置、P4 播报：[视觉链路](VIDEO_UPLINK.md)。
- 默认端口 8000；运行数据在仓库 `.local/gateway/`。
- 默认关闭付费视觉调用，必须配置模型、API Key 和相机—P4 绑定后启用。
- 平台不转发执行器命令。Web 的事件确认只更新记录。

主模块为 `app.py`，接口文档在启动后的 `/docs`。`safety_api.py` 聚合 P4，`video_api.py` 管理视频源与有界缓存，`vision_api.py` 定时调用豆包并发送鉴权通知，`voice_api.py` 提供 Web 文字流。
