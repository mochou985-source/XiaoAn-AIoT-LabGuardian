# S3 与 P4 串口链路

P4 与 S3 使用以下双向 UART。用户已确认两板通信可用；换固件或接线后仍应检查递增序号与匹配 PONG。

## 已确定的问题与修改

- 原程序上电前 60 秒完全不发送帧；现启动后首个采样周期就发，每 2 秒一帧，即使所有传感器失效也发元数据。
- 原字段 `seq/uptime/quality/gas_stable` 与 P4 的 `s3_*` 元数据不同。现发送 `s3_seq`、毫秒 `s3_uptime_ms`、位标志 `s3_quality_flags`、`s3_warmup_pct`。旧 `quality` 是百分制评分，不能直接改名为位标志。
- 原读取失败继续发送旧温湿度、默认 eCO₂=400/TVOC=0；现坏通道或仍在启动观察期的通道省略。元数据到达只说明链路在线，不代表传感器证据完整。
- JSON 为一行扁平数值对象，以 CRLF 结束，最大缓冲 320 字节；P4 原来同时接受 LF/CR，因此原问题不是缺少 CR。
- 增加无硬件动作的 `CMD:PING:<uint32>` → `PONG:<相同uint32>\r\n`。严格匹配 `CMD:BUZ:0/1`、`CMD:DOOR:0/1`、`CMD:FAN:0..100`；损坏长行整行丢弃，PONG 与 JSON 不交错发送。
- SGP30 现在维持 1 Hz IAQ 测量，并验证返回的两个 CRC；DHT 与 UART 发布保持 2 秒。保留原项目 MQ 60 秒、SGP 180 秒的启动观察期，这不是气体传感器标定或安全检测认证。温度偏移仍保留原 `-2.5°C` 配置，需要对照实物参考温度计校准。

## 实際配置与接线

两端均为 **3.3 V TTL、115200、8 数据位、无校验、1 停止位、无流控**。

| S3 Sensor 项目 | 连接方向 | P4 labguardian_p4 项目 |
|---|---|---|
| UART1 TX，GPIO43 | → | UART3 RX，GPIO4 |
| UART1 RX，GPIO44 | ← | UART3 TX，GPIO5 |
| GND | ↔ | GND |

GPIO 号不是排针序号，也不要求两端 UART 控制器编号相同。S3 使用 native USB Serial/JTAG 作为日志控制台；该 USB 日志接口与 GPIO43/44 上的 UART1 数据链路不同。某些板载 USB-UART 桥也连接 43/44，接入 P4 前需按实际板原理图确认不存在两路 TX 同时驱动 S3 GPIO44；目前没有板型号资料，不能判定用户板是否存在此电气冲突。不要将 RS-232 电平或 5 V UART TX 直接接到 GPIO。

S3 其余当前配置：DHT GPIO4，MQ-2 ADC1_CH6/GPIO7，SGP30 SDA9/SCL10，蜂鸣器 GPIO2 低有效，舵机 GPIO1，风扇控制 GPIO41/42（当前驱动按 PWM/DIR 输出，实际驱动板接口类型仍需核实）。本次没有实际驱动测试或烧录。

## 质量位合同

| 位值 | 含义 | 当前帧省略字段 |
|---|---|---|
| 1 | DHT 读取或数据校验失败 | temp、humidity |
| 2 | MQ ADC 读取失败 | smoke |
| 4 | SGP 读取或 CRC 失败 | co2、tvoc |
| 8 | MQ 启动观察期 | smoke |
| 16 | SGP 启动观察期 | co2、tvoc |

位可以叠加。`s3_warmup_pct` 只说明气体通道启动观察进度；健康的温度不能因为另一个气体通道预热而被禁用。P4 配套修改按位清对应通道 mask、接受只有 seq/uptime 的元数据帧为“在线但未知”。应成对部署本次两个工程。

## 可执行验证

1. 在 ESP-IDF 5.5.4 环境中执行 `idf.py -C firmware/sensor_s3 build`。本次工作仅编译，固件烧录由用户执行。
2. 无需硬件的协议回归：`python tests/run_protocol_tests.py`；使用本机 GCC，验证 uint32 边界、数值 JSON、CRLF、坏字段省略、缓冲边界和严格命令解析。
3. 用户完成接线与刷入后，在 S3 原生 USB 日志中查看 `UART queued=1 seq=...` 持续递增；在 P4 查看成功解析帧数与最近帧年龄，再查看 PING 对应 PONG 是否匹配。仅 S3 queued 日志只能证明已提交本机 UART 发送。
4. 若需隔离 S3 单板，先断开 P4 串口连接，用单独 **3.3 V USB-UART** 适配器：适配器 RX 接 S3 GPIO43、TX 接44、GND共地。执行 `python tests/uart_probe.py --port COMx --seconds 10`。该脚本仅发送 PING，不发送蜂鸣器/风扇/门锁指令；至少两帧递增 seq 且匹配本次 PONG 才返回成功。S3 原生 USB COM 口仅输出日志，不能代替此适配器链路。

只收到帧、没有 PONG：优先排查 P4 TX→S3 RX 方向；只有 S3 PING接收日志、P4收不到PONG/JSON：优先排查 S3 TX→P4 RX 方向。两者都没有时再核对板端 GPIO、共地、固件版本、逻辑电平和连接对象，不能凭日志初始化成功排除接线问题。

官方核对依据：[Espressif S3 USB Serial/JTAG 控制台](https://docs.espressif.com/projects/esp-idf/en/v5.2.1/esp32s3/api-guides/usb-serial-jtag-console.html)、[ESP32-S3 数据手册](https://www.espressif.com/sites/default/files/documentation/esp32-s3_datasheet_en.pdf)、[Sensirion SGP30 数据手册](https://admin.sensirion.com/media/documents/984E0DD5/61644B8B/Sensirion_Gas_Sensors_Datasheet_SGP30.pdf)。
