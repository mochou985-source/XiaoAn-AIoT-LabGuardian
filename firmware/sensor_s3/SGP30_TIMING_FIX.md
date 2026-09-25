# SGP30 在约 16 秒后连续失败：时序修正

用户日志中 `flags=0x18` 是 MQ 与 SGP 启动观察期；`0x1c` 增加了 SGP 测量失败位。约 27 秒再次初始化来自程序连续失败三次后等待 10 秒重试，因此重新预热。它不证明 SGP30 损坏，也不是 UART 断链。

本次可从代码确认的问题：

- `sdkconfig` 的 `CONFIG_FREERTOS_HZ=100`，一拍 10 ms。原 `vTaskDelay(pdMS_TO_TICKS(15))` 换算成一拍，受调用时刻影响可能不足 10 ms，不能保证 IAQ 命令要求的最长 12 ms。
- 原湿度补偿命令 `0x2061` 后立即发送 `0x2008`，未给前一命令最长 10 ms 的执行时间。
- 原失败分支没有记录 I2C 写、读、CRC、范围校验中的具体失败阶段。

现用向上取整并增加一拍相位余量的等待函数；100 Hz 下 IAQ 等待三拍（至少 20 ms），初始化与湿度补偿等待两拍（至少 10 ms）。保留 IAQ 1 Hz 调度、UART 2 秒发布、CRC 校验、连续三次失败后 10 秒重试，以及现有启动观察时间。没有发送总线广播复位或执行传感器自检。

SGP30 初始化前 15 秒固定输出 eCO₂=400 ppm、TVOC=0 ppb 是厂商规定的正常行为；本项目不会把该组值判为失败。修正与日志时间点相符，但需要更新 S3 后观察，才能确认实物异常是否完全解决。

## 验证与刷入后观察

- 主机时序测试：`python tests/run_timing_tests.py`，检查 100/128/250/1000 Hz 下最不利 tick 相位仍满足等待时间。
- 原串口协议回归：`python tests/run_protocol_tests.py`。
- 编译：`idf.py build`；本次不自动烧录。
- 本修正版更新的是 **S3 Sensor 固件**，若要应用，需用户重新刷入这次编译产物；刷完应出现 `SGP30 timing fix: tick_hz=100 ...`。仅此前 UART 修正版没有这项日志。
- 连续观察至少 3 分钟：`sgp=1` 应越过 15 秒阶段；180 秒后 SGP 启动观察位可清除。若仍失败，提供新日志的 `measure command failed` / `result read failed`（含实际等待微秒）/ `CRC failed`，据此继续定位。不能仅凭初始化命令成功认定测量正常。

依据：[Sensirion SGP30 数据手册，§6.2、§6.3、表 10/13](https://admin.sensirion.com/media/documents/984E0DD5/61644B8B/Sensirion_Gas_Sensors_Datasheet_SGP30.pdf)、[Sensirion 官方驱动的命令等待常量](https://github.com/Sensirion/embedded-sgp/blob/master/sgp30/sgp30.c)。
