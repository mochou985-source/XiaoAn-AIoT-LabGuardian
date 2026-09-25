# Maix WiFi 视频、豆包视觉与 P4 播报

MaixCAM Pro 独立拍摄并通过 WiFi 上传 JPEG。网关保留各相机最新帧，通过 MJPEG 提供连续视频，并默认每 10 秒抽取新鲜图像调用豆包视觉 API。AI 调用不会占用摄像头循环，既不等待 P4 取图，也不使用 P4 的人脸图像。

## 注册视频源

网关启动并初始化教师后，在 `/docs` 或 API 客户端登录账号取得教师令牌；账号登录接口和请求字段见 `/docs` 的 accounts 路由。携带 `Authorization: Bearer <教师令牌>` 调用：

```http
POST /api/v1/video/sources
Content-Type: application/json

{"name":"电子实验台"}
```

响应包含 24 位十六进制 `id`、只返回一次的 `upload_key`、`upload_path` 和 `stream_path`。列表不返回密钥，数据库仅存其 SHA-256。最多注册 8 个源，删除源会撤销对应上传权限。

将 id 和 upload_key 填入 Maix 的私有 `config.json` 中 `wifi_uplink`，同时设置 `enabled:true`、网关 URL、实际 `wifi_interface`。当前上行最多 2 帧/秒，单帧最大 192 KiB、640×480，属于低帧率实时预览，不是 25/30 fps 视频编码。摄像头默认 320×240、3 fps。

上行 `POST upload_path` 使用 `Content-Type:image/jpeg` 和 `X-Upload-Key`、`X-Frame-Seq`、`X-Frame-Id`、`X-Frame-Boot`、`X-Frame-Age-Ms`。只保留一帧待发图片，网络故障退避，不累计图片队列；旧帧、倒序帧、无效 JPEG 和未授权上传被拒绝。JPEG 只存内存，3 秒过期。最多每源 4 位、总计 16 位视频观众。

Web 可用响应的 `stream_path` 查看平台转发画面；相机同网段调试另提供 `http://MaixIP:41043/stream.mjpg` 和 `/status.json`。观看是可信局域网公共读取，上传和注册分别鉴权。

## 启用豆包与 P4 通知

复制 `vision.config.example.json` 为本地 `vision.config.json`，填写实际模型 ID 和相机源 id 对应的 P4 局域网地址，设 `enabled:true`。P4 URL 当前仅接受字面 RFC1918 IPv4、HTTP 80 端口。不要填写网关自己的地址。

在启动网关的同一终端设置下列环境变量（真实值不要提交）：

```powershell
$env:LABGUARDIAN_VISION_CONFIG = (Resolve-Path gateway/vision.config.json).Path
$env:ARK_API_KEY = '<豆包 Ark API Key>'
$env:LABGUARDIAN_P4_NOTICE_KEY = '<与 P4 CFG_VISION_NOTICE_TOKEN 相同的随机密钥>'
```

默认周期 10 s，可调 5～300 s；接口为火山方舟 Chat Completions 的图片理解内容格式。模型必须是账号实际可用的视觉模型或推理接入点。未配置时服务保持关闭，不产生 API 费用。

模型输出限制为 `outcome`（attention/no_obvious_risk/uncertain）、短 `summary` 与人工核查 `action`。分析超时、结构错误、结果超过 30 s、相机断线或重启时不下发。模型不能推断断电状态、气体浓度，也不生成设备控制命令。

通知通过 P4 `POST /api/vision/notice`，携带独立 `X-Vision-Key` 和帧编号、通知编号、年龄。P4 校验密钥、大小、结构、时效与近期重复编号；有风险的短文本直接流式 TTS，避免再等一次语言模型。P4 语音忙或本地报警待处理返回 409，本周期结果不排队补播。其余结论仅更新状态。

`GET /api/v1/vision/status` 查看最近分析与交付状态。`accepted_by_p4` 只代表 P4 接口接受，不代表扬声器已完整播放，更不代表硬件已动作。视觉提示后由人到 P4 处置中心确认操作。

工作台的视频地址可填写 http://网关IP:8000/api/v1/video/sources/实际24位源ID；页面自动读取该源 status.json 并显示平台 stream.mjpg。也支持 Maix 直连地址。

sources 配置结构示例（用真实注册 id 和 P4 地址替换）：

```json
{"enabled":true,"model":"YOUR_MODEL","interval_seconds":10,"sources":{"aaaaaaaaaaaaaaaaaaaaaaaa":{"p4_url":"http://192.168.1.25","notice_key_env":"LABGUARDIAN_P4_NOTICE_KEY"}}}
```
