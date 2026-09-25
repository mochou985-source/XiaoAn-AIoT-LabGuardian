# MaixCAM Pro 独立 WiFi 相机

运行环境：MaixCAM Pro、MaixPy v4、Python requests。复制本目录 `main.py`、`frame_server.py`、`wifi_uplink.py` 到设备同一应用目录；将 `config.example.json` 复制为 `config.json` 并按实际网关配置。

1. 在设备系统中连接 WiFi。本程序读取实际网卡地址，不代改系统网络。
2. 在网关注册视频源，填入返回的 source_id、upload_key 和 gateway_url，打开 wifi_uplink.enabled。
3. 核对 WiFi 网卡名（默认 wlan0），运行 `python3 main.py`。
4. 浏览器可访问相机 `http://相机IP:41043/stream.mjpg` 调试；平台画面使用网关返回的 stream_path。
5. 按 [平台配置](../../gateway/VIDEO_UPLINK.md)启用豆包定时分析和 P4 语音通知。

无需相机端 YOLO 模型；图像分析由平台调用豆包完成。相机与 P4 无直接数据连接。本机屏幕显示可用 display 控制；P4 的本机人脸摄像头与这里的现场视频完全独立。

默认 320×240、3 fps 采集，上传最多 2 fps。后台上传仅保留最新待发帧，网络故障不会无限积压。WiFi socket 使用 Linux SO_BINDTODEVICE，运行账户需要相应权限，绑定失败时不切换其他网卡。直连预览为可信局域网公共只读服务。

配置文件包含私有上传密钥，已被 .gitignore 排除。模板默认关闭上传；启用前必须填写真实注册结果。摄像头或网络不可用时显示断开，不生成替代图片。
