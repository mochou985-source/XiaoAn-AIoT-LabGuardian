# 发布验证记录

验证日期：2026-09-25。以下结果针对本次仓库发布副本。测试没有烧录或操作真实风扇、舵机、门锁，也没有调用付费视觉/语音服务。

## 构建

| 项目 | 结果 | 环境与范围 |
|---|---|---|
| P4 固件 | 通过 | ESP-IDF 5.5.4，配置由无密钥模板生成；labguardian_p4.bin 占用 0x594800 字节，应用分区剩余约 30% |
| S3 固件 | 通过 | ESP-IDF 5.5.4，生成 Sensor.bin，应用占用 0x407a0 字节，应用分区剩余约 75% |
| web_console | 通过 | npm ci、npm run build；包含供 P4 嵌入的压缩静态资源 |
| web_console_public | 通过 | npm ci、vinext 生产构建和渲染测试 |
| 平台与 Maix Python 源码 | 通过语法检查 | Maix 相机驱动仍需在 MaixCAM Pro 真机运行 |

本机 ESP-IDF 版本字符串含 `-dirty`。P4 验证使用已下载的匹配版本组件缓存：组件注册服务在本次联网解析时返回了无效 JSON，因此不把这次构建视为“全新机器从网络下载依赖”的验收。离线缓存关闭组件管理器后，缓存 CMake 的组件名从 `espressif__xxx` 映射为 `xxx`；缓存、工具链和生成物均不上传。普通构建仍使用仓库中的组件 manifest 和锁定的 Web 依赖。

Windows 构建启用 Ninja 响应文件，避免长目录下的编译命令超过系统长度限制。ESP-Hosted 的 SDIO 内存不足恢复补丁随源码提供，应用方法见部署说明。构建仍有部分未识别的 USB 默认配置项、上游废弃 API、未使用变量和 Web 分包提示；这些提示没有阻止编译，也不能据此推定硬件可靠性。

## 软件回归

| 检查 | 结果与覆盖 |
|---|---|
| 平台视频、视觉与语音接口 | 23 项通过；新鲜度、断流/重启、截断 JSON、过期结果、P4 忙与关闭期间不发送旧通知 |
| 平台安全接口 | 23 项通过；节点 URL、身份、事件与控制权限边界 |
| Maix WiFi 上传 | 2 项通过；认证上传及帧元数据 |
| 主 Web 单元测试 | 13 项通过；视频源地址、数据新鲜度、未知值、报警、待办数量、SSE 提前结束 |
| 独立 Web 构建及测试 | 7 项通过；默认页面不虚构在线设备，视频地址与待办统计 |
| 语音 C 解析器 | 通过；SSE 分块、UTF-8、结束标记、取消与提前断流 |
| S3 C 协议及计时 | 通过；生产序列化、指令解析和传感器计时逻辑 |
| 本地安全规则核心 | 通过；缺失/过期/部分通道、阈值、锁存、确认、恢复、重复读数 |
| GT911 触摸读数 | 通过；实际驱动函数读写失败上报及有效坐标保留 |
| ESP-Hosted SDIO 接收 | 5 项通过；实际接收函数内存不足、退避与恢复 |
| 本地唤醒应答资产 | 通过；WAV/PCM 一致、24 kHz/16 bit/mono、非静音 |

常用复核命令（仓库根目录，已安装 Python 测试依赖和原生 GCC）：

```powershell
python -m pip install -r gateway/requirements.txt httpx requests
python -m unittest discover -s tests -p "test_*api.py"
python -m unittest discover -s gateway/tests
python -m unittest discover -s tests -p test_wifi_uplink.py
python tests/run_voice_parser_tests.py
python tests/test_gt911_error_propagation.py
python tests/test_sdio_rx_retry.py
python firmware/sensor_s3/tests/run_protocol_tests.py
python firmware/sensor_s3/tests/run_timing_tests.py
python tools/wake_reply/tests/validate_asset.py
```

## 尚需实机确认

1. P4 长时间屏幕、人脸预览及触摸持续响应；相机画面逆时针 90°。
2. S3 数据新鲜度、PONG、实际驱动板电平及风扇/舵机动作。软件应答不能替代转速或门位反馈。
3. Maix WiFi 连续视频、断网恢复、平台抽帧、实际豆包模型输出及 P4 鉴权通知。
4. “你好小安”应答、长句流式播放尾音、网络中断，以及视觉提示遇到语音忙时的表现。
5. 热点互访、手机二维码地址和节点注册。

验收流程见 [产品原型与联调](PRODUCT_PROTOTYPE.md)。本仓库没有把上述实机项目标为已经通过。
