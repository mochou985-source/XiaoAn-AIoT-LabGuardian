# 本地唤醒应答

固定短句：`我在。`；MiMo 官方预置中文女声：`冰糖`；24,000 Hz、16 bit、单声道、小端 PCM。
真实合成资产为 53,760 字节（1.12 秒），由已有 MiMo 服务生成并嵌入固件。
唤醒播放不联网，不临时发起 TTS，不读取用户语音。

`wake_reply_play(cancelled, user)` 阻塞到音频队列排空、I2S 恢复录音时钟，并留出 100 ms 静音间隔。
调用者必须先关闭 WakeNet，并在最后重新检查唤醒代次及安全状态，才开始录音。不要在播放期间持有业务控制锁。
取消回调在播放开始前后、分块写入和静音间隔均检查；业务取消路径还应调用
`audio_manager_stop_playback()`，使等待播放结束时也能立即丢弃排队音频。
组件不会自行开始录音、恢复 WakeNet 或修改业务忙状态。失败不继续录音。

日常 MiMo TTS 默认也为冰糖。可在 `project_config.h` 覆盖 `CFG_MIMO_TTS_VOICE`、
`CFG_MIMO_TTS_STYLE`，或调用 `mimo_tts_set_voice()`，新请求使用新配置，已在流式播报的请求不受影响。
本地唤醒音频固定为这次生成的冰糖；更换默认音色时需同时重新生成本资产，避免两种声线。
`assets/wake_reply.json` 记录文本、格式、生成模型和 SHA-256，不包含凭据。

音色与格式依据：[MiMo 官方语音合成文档](https://mimo.mi.com/docs/zh-CN/quick-start/usage-guide/audio/speech-synthesis-v2.5)。
这是软件集成；仍需上板试听扬声器音量、尾音完整性和实际回声，不宣称已完成声学验收。
