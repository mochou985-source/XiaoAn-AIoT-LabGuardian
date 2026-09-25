# 唤醒音频资产与回归检查

已恢复原项目的冰糖音色及原有实验助教风格；在线流式 TTS 与本地应答保持一致。

试听文件 `wake_reply.wav` 与固件 PCM 内容相同：MiMo 冰糖，『我在。』，24 kHz / 16 bit / mono，1.12 秒。
生成器只使用既有 MiMo 配置；不打印或持久化密钥。替换音色时同时修改生成器 voice/style、TTS 默认值并重新生成资源。

在项目根目录重新生成（需网络和既有 MiMo 额度）：

```powershell
python tools/wake_reply/generate_reply.py --config components/project_config/include/project_config.h --out components/wake_reply/assets
```

若电脑代理无法握手但官方端点直连正常，增加 `--direct`，仍执行正常 TLS 证书验证。不要关闭证书验证。

Windows MinGW GCC 主机回归（不访问音频设备、不调用API）：

```powershell
python tools/wake_reply/tests/validate_asset.py
gcc -std=gnu11 -Wall -Wextra -Werror -Itools/wake_reply/tests/stubs -Icomponents/wake_reply/include components/wake_reply/wake_reply.c tools/wake_reply/tests/test_wake_reply.c -o tools/wake_reply/tests/test_wake_reply.exe
tools/wake_reply/tests/test_wake_reply.exe
```

覆盖完整播放、播放前取消、初始化后取消、分块中取消、begin/write/end失败、尾段取消；不替代上板声学测试。
