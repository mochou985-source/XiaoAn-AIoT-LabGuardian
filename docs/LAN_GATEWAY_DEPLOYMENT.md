# 部署当前系统

## 1. 网络和分工

P4、MaixCAM Pro、运行网关的电脑和浏览器接入同一个可互访局域网。热点必须关闭客户端隔离。P4 的 WiFi 由板载 ESP-Hosted 协处理器提供；保留与板型匹配的 C6 固件，根目录工程不包含来源不明的 C6 固件镜像。

P4 不接收现场图片。Maix 通过 WiFi 上传到平台，平台调用豆包并向 P4 发短文本通知。本地摄像头只作人脸识别。

## 2. 服务平台和 Web

以下命令从仓库根目录运行。Windows 使用 Python、Node.js 和 ESP-IDF 各自正常安装的终端。

```powershell
python -m venv gateway/.venv
gateway/.venv/Scripts/python.exe -m pip install -r gateway/requirements.txt
cd web_console
npm ci
npm run build
cd ..
powershell -ExecutionPolicy Bypass -File tools/start_prototype.ps1 -Mode gateway -BindAddress 0.0.0.0
```

浏览器访问 `http://网关IP:8000/`；健康检查为 `/health`。运行时数据库和报告写入 `.local/gateway/`。允许操作系统防火墙在专用网络放行 TCP 8000。服务在可信局域网内提供公共只读状态；面向公网时必须另配 TLS、访问控制和反向代理，不要直接映射设备 HTTP 端口。

另开终端初始化第一个教师账号，PIN 交互输入，不写入命令历史：

```powershell
gateway/.venv/Scripts/python.exe gateway/bootstrap_teacher.py --name 教师 --account teacher
```

工作台登录后配置网关和 P4 地址。教师可注册 P4 节点、查看锁存事件并确认事件。确认是管理记录，不直接复位 P4 或改变执行器。视频源与豆包分析配置见 [VIDEO_UPLINK](../gateway/VIDEO_UPLINK.md)。实验指导的网关文字接口可配置 `OLLAMA_URL` 与 `OLLAMA_MODEL`；它与 P4 默认 MiMo 语音链路是独立入口。

`web_console_public` 是另一套独立界面源码，可在该目录 `npm ci`、`npm run dev` 或 `npm run build`。它需要显式连接实际后端；仓库没有自动创建公网服务。主要联调入口推荐上面的同源网关工作台。

## 3. P4 终端

在 ESP-IDF 5.5.4 终端从仓库根目录运行：

```powershell
Copy-Item components/project_config/include/project_config.h.example components/project_config/include/project_config.h
# 编辑 project_config.h，填入 WiFi、MiMo 与网关信息
idf.py set-target esp32p4
git apply --check tools/patches/esp_hosted_3.0.8_sdio_rx_oom.patch
git apply tools/patches/esp_hosted_3.0.8_sdio_rx_oom.patch
idf.py build
# 连接自己的板卡后，自行选择正确端口烧录
idf.py -p COM5 flash monitor
```

`CFG_WIFI_SSID/PASSWORD` 配置热点；`CFG_MIMO_API_KEY` 配置语音服务；`CFG_LLM_API_KEY` 配置对话服务；`CFG_WEB_CONSOLE_URL` 填可从手机访问的网关 URL。`CFG_VISION_NOTICE_TOKEN` 与网关环境变量保持一致，使用独立随机 32～96 字符密钥。模板中留空表示关闭通知接口。

工程包含当前人脸模型和 ESP-WHO 定制组件；其余依赖由 ESP-IDF 组件管理器下载。不要覆盖生成的链接脚本。默认 SDK 面向当前 P4 屏幕、摄像头及芯片修订版，换板前核对引脚、PSRAM、LCD、C6/SDIO 和相机型号。

`set-target` 完成后对下载的 ESP-Hosted 3.0.8 应用随仓库提供的 SDIO 恢复补丁。若 `git apply --check` 提示不匹配，先运行 `python tests/test_sdio_rx_retry.py --check-only` 判断是否已应用；不要重复或强制打补丁。组件更新后必须重新核对。

二维码指向配置的 Web 服务。热点尚未连接、地址不可达或后台未启动时，应先修复网络，而不是把空白地址当成二维码故障。

## 4. S3

```powershell
cd firmware/sensor_s3
idf.py set-target esp32s3
idf.py build
idf.py -p COM9 flash monitor
```

COM5、COM9 只是示例，按实际串口修改。UART 接线和传感器观察期见 [UART_LINK](../firmware/sensor_s3/UART_LINK.md)。屏幕更新周期约 250 ms，S3 发布周期 2 s；二者不是相同采样频率。

## 5. 验收顺序

先验证 P4 屏幕持续响应和 S3 序号/PONG，再验证执行器；随后接 Maix 视频、豆包分析、P4 语音通知。不要用 UI 的“已发送”替代电平、风扇转动或舵机位置检查。实体设备验收项见 [PRODUCT_PROTOTYPE](PRODUCT_PROTOTYPE.md)。
