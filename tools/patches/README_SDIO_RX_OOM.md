# ESP-Hosted 3.0.8：SDIO 接收 OOM 恢复补丁

适用组件：`espressif/esp_hosted` 3.0.8，官方提交 `b5f89904e64bf275156ed735bc3a0bc1efad48cf`。
文件：`managed_components/espressif__esp_hosted/host/mcu/eh_host_mcu_transport/src/eh_host_bus_sdio.c`。
基线与该官方提交源码一致，本问题不是此前本地修改引入。

## 问题与改动

接收任务先清除 `NEW_PACKET` 中断，再分配 DMA 缓冲。原代码分配失败后回到无限等待新中断，但本次数据尚未读取，通知已经清除；没有新的中断时，即使之后内存释放也不会重试。实物日志出现 `dma_alloc(7168) failed`、`rx_get_buffer(7140) failed`，随后 HTTP 和 WiFi RPC 超时。

补丁仅修改该驱动文件：

- 保留未读取的传输，在 OOM 时每 20 ms 重试缓冲分配，不依赖另一条中断。
- 退避期间释放总线锁，允许 TX、其他线程和停止操作继续；检查 `s_running`，停止后不再分配或读取。
- 首次 OOM 与恢复各记录一次日志，避免持续告警刷屏。
- 仅在 SDIO 数据读取成功后推进 `sdio_rx_byte_count`。读失败不再把未确认读取的数据计为已消费。

本补丁解决接收恢复缺口，不增加 DMA 内存、不保证持续内存不足时网络可用，也不表示已解决所有界面卡顿。实际总线读失败仍沿用原有错误处理；不在此补丁中重置协处理器或重构传输协议。

## 更新组件后的检查

组件管理器可能覆盖 `managed_components`，每次更新后在项目根目录运行：

```console
python tests/test_sdio_rx_retry.py --check-only
python tests/test_sdio_rx_retry.py --cc gcc
```

第二条命令需要主机 GCC 兼容编译器（不是 ESP 交叉编译器）。Windows 可传 `--cc D:/mingw64/bin/gcc.exe`。脚本直接从当前实际驱动提取缓冲函数、重试函数及整个接收任务，替换硬件调用为故障注入桩，覆盖连续 OOM 后无第二次中断恢复、退避释放锁、停止退出、读取失败不推进计数、正常读取和计数回绕。不会修改组件。

若检查提示补丁缺失且组件仍为上述精确基线，先审核补丁，再手动应用：

```console
git apply --check tools/patches/esp_hosted_3.0.8_sdio_rx_oom.patch
git apply tools/patches/esp_hosted_3.0.8_sdio_rx_oom.patch
```

新版本若已经修复或上下文变化，不要强制应用；按新实现审查恢复逻辑并更新测试。此补丁不自动替换整个第三方组件，不升级依赖。

## 验证范围

已用当前工程实际 ESP-IDF 编译参数执行该文件 `-fsyntax-only`，并通过主机故障注入测试。真实硬件需要再次验证：语音/TLS和画面同时工作，若出现 OOM，应随后记录 `RX DMA buffer available; resuming pending read`，网络/RPC恢复；没有持续 OOM 时不应出现重试日志。未把主机模拟测试写成实物已验证。

官方基线：https://github.com/espressif/esp-hosted-mcu/blob/b5f89904e64bf275156ed735bc3a0bc1efad48cf/host/mcu/eh_host_mcu_transport/src/eh_host_bus_sdio.c
