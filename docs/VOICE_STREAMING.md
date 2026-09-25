# 实验智护语音链路

## 实际实现边界

录音端是 ES8311、16 kHz PCM16LE 单声道（采集时从有效立体声时隙抽取）。MiMo ASR 上传一段已经结束的 WAV，并以 SSE 接收识别文字；这不是实时麦克风上传。

识别完成后，LLM 用 `stream:true` 返回自然语言增量，关闭思考，不再等待 `screen_summary/spoken_reply` JSON。首个完整短句立即进入 TTS。MiMo `mimo-v2.5-tts` 的 `delta.audio.data` 音频块逐块解码，再进入有限长度的 PSRAM PCM 队列。模型输出和播音可以重叠。

MiMo 官方输出为 **24 kHz、PCM16LE、单声道**。旧代码中 `audio.sample_rate=16000` 没有文档依据，已移除；阻塞、异步和增量播放统一走同一条 24 kHz 路径。录音/唤醒恢复到 16 kHz。显式播放接口也支持 16 kHz 本地 PCM。

本版为半双工，没有实现声学回声消除。播放时停止录音与唤醒识别；屏幕取消和安全事件可以打断播放，不能宣称“说话即可打断”。

## main 集成

1. 继续初始化 `llm_client_init()`、音频设备；增加 `voice_session_init(callback, user)`。
2. 录音结束后把单声道 PCM 交给 `voice_session_start_pcm(..., &turn_id)`。接口在返回前复制 PCM，调用方随后可释放。
3. 回调 `TRANSCRIPT` 是识别完成文本，`REPLY_DELTA` 是增量片段，`REPLY_FINAL` 是完整回复。回调 event 内文本仅在回调期间有效；跨任务投递必须复制。
4. `STATE` 为 ASR、THINKING、SPEAKING、DONE、CANCELLED 或 ERROR。按 `turn_id` 过滤旧 UI 消息。取消中 `busy()` 保持 true，收到终态后再允许新录音。
5. `voice_session_cancel()` 非阻塞，立即标记停止并请求音频工作线程退出。连接/TLS/响应头阶段最坏仍可能等待当前 10 秒 socket 超时；进入正文读取后每秒检查取消。安全主循环不会等待网络。
6. `voice_session` 不自动重新开启唤醒；由 main 在终态结合安全界面决定。不得直接从事件回调同步发起下一轮请求。

安全监管仍由本地状态机负责。语音 LLM 只有只读解释能力，没有工具执行路径；传感器快照缺失、超过六秒或字段不全时，提示未知，不能把默认零值当正常。

## 背压、错误与诊断

- 句子队列最多 4 条，每条最多 240 UTF-8 字节；不切断多字节字符或把 3.3V 拆成两个句子。
- 音频队列最多 12 块，每块最多 2048 字节，数据在 PSRAM。PCM 生产者会等消费者，不无限增长。
- 回调、队列、HTTP、TTS 任何阶段失败都发 ERROR。缺失 SSE `[DONE]`、模型达到长度限制、空音频、异常 JSON 开头均不记作完成。已经播放过的有效前缀无法撤回，界面要显示“回答未完成”。
- 取消不强制删除他人的任务，不释放正在使用的缓冲区，不由另一任务释放 mutex；工作线程自己结束，资源所有者负责清理。
- 日志输出每轮 ASR 耗时、首个文本、首句、首段 PCM 入队、总时长和句数，不打印 API key 或完整云端错误体。`first_pcm_ms` 是 PCM 入队时刻，不是声学测量的扬声器起声时刻。
- 录音尾静音默认从 1.3 秒调整为 1.0 秒。它是初始交互参数，需在实际麦克风/噪声条件下验证误截断率。

## 网页端可选接口

在网关 `app.py` 完成现有 `retrieve` 定义之后注册：

```python
from voice_api import create_voice_router
app.include_router(create_voice_router(retrieve))
```

可再传入第二个只读函数 `safety_context(node_id) -> dict` 注入权威安全快照。未接入时安全状态为未知。`POST /api/v1/voice/stream` 接收现有实验 AI 的 `question/experiment/current_step/latest_measurement/measurements/calculation_summary/session_id` 字段。返回 `meta/delta/done/error` SSE；所有事件携带 request_id，delta.text 为片段，done.answer 为全文。AbortController 关闭连接后停止交付事件并释放后端资源。

此网页接口复用本机 `OLLAMA_URL/OLLAMA_MODEL`，是实际流式**文本**回答，不提供 ASR 或 TTS 音频；它与板端 MiMo 音频链路独立。网关同时最多 4 路请求，未启动 Ollama 或模型不存在时返回结构化错误，不伪造回答。

## 验证

`python tests/run_voice_parser_tests.py` 验证任意 HTTP 分包、CRLF、多行事件、终止事件、截断、过长事件、取消、UTF-8 边界和小数分句。

`python tests/test_voice_api.py` 在安装网关依赖后离线验证 SSE 片段、断流、长度限制、JSON/工具拒绝、取消和路由合同。无需云端请求或密钥。

硬件验收仍需：真实 MiMo 首段音频时延、长短句衔接、扬声器采样率/音调、取消停止时长、失网恢复、连续 100 轮的堆内存与任务计数。代码编译/离线测试通过不等于上述硬件指标已经测得。

## 官方协议依据

- [MiMo TTS 流式调用与 24 kHz PCM](https://mimo.mi.com/docs/en-US/quick-start/usage-guide/audio/speech-synthesis-v2.5)
- [MiMo ASR 单段音频输入及 SSE 输出](https://mimo.mi.com/docs/en-US/api/audio/Speech-Recognition)
- [MiMo Chat Completions](https://mimo.mi.com/docs/en-US/api/chat/openai-api)
- [Ollama Chat](https://docs.ollama.com/api/chat)、[流式 NDJSON](https://docs.ollama.com/api/streaming)
