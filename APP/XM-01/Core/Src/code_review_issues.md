# 代码审查问题清单

> 生成时间：2026-07-27  
> 审查范围：`Core/Src/*.c` + `Core/Inc/*.h`  
> 状态说明：⬜ 待确认 / ✅ 已修复 / ❌ 已确认忽略

---

## 🔴 严重

### S1 — `volatile` 缺失导致编译器优化错误读取共享变量
- **文件**: `main.c:5-8` / `main.h:43-46`
- **状态**: ✅ 已修复 (2026-07-27)
- **问题**:
  ```c
  // main.c — ISR 写、任务线程读，但无 volatile
  unsigned short sensor_uart_rx_len = 0;
  unsigned char  sensor_uart_rx_buffer[SENSOR_RX_BUFFER_SIZE];
  unsigned short output_uart_rx_len = 0;
  unsigned char  output_uart_rx_buffer[OUTPUT_RX_BUFFER_SIZE];
  ```
  编译器在 `-O1` 及以上优化时可将这些变量缓存到寄存器，任务线程永远读不到 ISR 更新后的值。
- **修复**: 声明和 `extern` 均加 `volatile`。
  ```c
  volatile unsigned short sensor_uart_rx_len = 0;
  volatile unsigned char  sensor_uart_rx_buffer[SENSOR_RX_BUFFER_SIZE];
  volatile unsigned short output_uart_rx_len = 0;
  volatile unsigned char  output_uart_rx_buffer[OUTPUT_RX_BUFFER_SIZE];
  ```

---

### S2 — 临界区后用错缓冲区，数据竞争仍然存在
- **文件**: `mySensor_deal.c:254-262`
- **状态**: ✅ 已修复 (2026-07-27)
- **问题**:
  ```c
  rt_enter_critical();
  myUSART2_DMA_Disable();
  rt_memcpy(local_buf, sensor_uart_rx_buffer, sizeof(local_buf)); // 拷贝到 local_buf
  myUSART2_DMA_Enable();
  rt_exit_critical();

  // ❌ 退出临界区后，用的是原始 sensor_uart_rx_buffer 而不是 local_buf
  if (extract_mattress_frame(sensor_uart_rx_buffer, sensor_uart_rx_len))
  ```
  临界区的目的是保护 `sensor_uart_rx_buffer`，但临界区结束后 `extract_mattress_frame` 仍然直接读 `sensor_uart_rx_buffer`，此时 ISR 可能已经开始写入新数据，导致读到脏帧。
- **修复**: 将 `extract_mattress_frame` 改为使用 `local_buf`，并同步保存长度。
  ```c
  uint16_t local_len;
  rt_enter_critical();
  myUSART2_DMA_Disable();
  local_len = sensor_uart_rx_len;
  rt_memcpy(local_buf, sensor_uart_rx_buffer, sizeof(local_buf));
  myUSART2_DMA_Enable();
  rt_exit_critical();

  if (extract_mattress_frame(local_buf, local_len))
  ```

---

### S3 — payload 长度未校验，访问 `payload[5..8]` 存在越界读
- **文件**: `myOutput_deal.c:382-388`
- **状态**: ✅ 已修复 (2026-07-27)
- **问题**:
  ```c
  // 只检查了命令类型，没有检查 payload_len >= 9
  if ((mcmd == 0xF0) && (scmd == 0x02))
  {
      unsigned short pack_no   = rx_frame.payload[5]; // ❌ 若 payload_len < 6 则越界
      pack_no   <<= 8;
      pack_no   |= rx_frame.payload[6];
      unsigned short pack_size = rx_frame.payload[7];
      pack_size <<= 8;
      pack_size |= rx_frame.payload[8];               // ❌ 若 payload_len < 9 则越界
  ```
- **修复**: 访问前加长度检查。
  ```c
  if ((mcmd == 0xF0) && (scmd == 0x02))
  {
      if (rx_frame.payload_len < 9) {
          SEGGER_RTT_printf(0, "payload too short: %d\r\n", rx_frame.payload_len);
          break;
      }
      // ... 后续访问安全
  ```

---

## 🟠 中等

### M1 — `s_pos - 1` 无符号下溢，循环越界遍历整个 FIFO
- **文件**: `myOutput_deal.c:331`
- **状态**: ✅ 已修复 (2026-07-27)
- **问题**:
  ```c
  static unsigned int s_pos = 0;
  // ...
  for (i = 0; i < s_pos - 1; i++)  // ❌ s_pos==0 时，s_pos-1 = 0xFFFFFFFF
  ```
  当 `s_pos` 被重置为 0 后（第323行），下次进入此 `for` 循环条件变为 `i < 0xFFFFFFFF`，会无限遍历整个栈空间。
- **修复**:
  ```c
  if (s_pos < 2) break;  // 少于2字节无法构成合法帧，直接跳过
  for (i = 0; i < s_pos - 1; i++)
  ```

---

### M2 — IAP 末包大小计算整数溢出
- **文件**: `myOutput_deal.c:415`
- **状态**: ✅ 已修复 (2026-07-27)
- **问题**:
  ```c
  // (total_pack_num - 1) * pack_size 若均为 uint16_t，乘积最大 65534 * 65534 溢出
  unsigned short temp_len = (s_iap.file_size - (s_iap.total_pack_num - 1) * s_iap.pack_size);
  ```
- **修复**: 使用 `uint32_t` 中间变量。
  ```c
  uint32_t already_sent = (uint32_t)(s_iap.total_pack_num - 1) * s_iap.pack_size;
  unsigned short temp_len = (unsigned short)(s_iap.file_size - already_sent);
  ```

---

### M3 — USART 中断优先级需确认，ISR 内调用 RT-Thread 内核 API
- **文件**: `stm32f4xx_it.c:207, 229`
- **状态**: ❌ 已确认忽略 — USART2 priority=2，USART3 priority=1，均不为0，符合RT-Thread要求
- **问题**:
  ```c
  // USART2_IRQHandler / USART3_IRQHandler 内
  rt_event_send(&uart_rx_event, 0x01);
  rt_event_send(&output_uart_rx_event, 0x01);
  ```
  RT-Thread 在 Cortex-M 上要求从 ISR 调用内核 API 时，该中断的 NVIC 优先级数值必须 **不为 0**（即不是最高抢占优先级）。若 USART 配置成 priority = 0，会触发内核断言或 HardFault。
- **检查方法**: 在 CubeMX 或 `MX_USART2_UART_Init` 中确认 `HAL_NVIC_SetPriority` 的值 ≥ 1。

---

### M4 — 临界区内 2048 字节 memcpy 阻塞调度
- **文件**: `mySensor_deal.c:254-259`
- **状态**: ❌ 已确认忽略 — DMA 停止期间必须完成拷贝，临界区无法缩短，现有结构合理
- **问题**:
  ```c
  rt_enter_critical();       // 关调度器
  myUSART2_DMA_Disable();
  rt_memcpy(local_buf, sensor_uart_rx_buffer, sizeof(local_buf)); // 2048 字节
  myUSART2_DMA_Enable();
  rt_exit_critical();        // 开调度器
  ```
  `rt_enter_critical()` 在 RT-Thread 中关闭调度器，2048 字节 memcpy 期间所有同优先级及低优先级任务无法抢占，影响实时性。
- **修复建议**: 缩小临界区，只保护 `rx_len` 读取和 DMA 停止/启动操作，memcpy 移到临界区外执行。

---

## 🟡 轻微

### L1 — CRC 函数名与实现不符
- **文件**: `protocol_parser.c:27` / `protocol_parser.h:50`
- **状态**: ✅ 已修复 (2026-07-27) — 重命名为 `Protocol_Checksum16`
- **问题**: 函数名为 `Protocol_CRC16_CCITT`，但实现是 **16位累加和**，与 CCITT 多项式算法无关，容易误导后续维护者。
- **修复**: 改名为 `Protocol_Checksum16` 或在注释中明确说明。

---

### L2 — `static unsigned short seq` 疑似死变量
- **文件**: `myOutput_deal.c:880`
- **状态**: ❌ 已确认忽略 — `seq` 在第931行 `Protocol_BuildFrame` 的 seq 参数中有使用，非死变量
- **问题**:
  ```c
  static unsigned short seq;       // 静态变量
  if (s_iap.try_cnt == IAP_TRY_CNT)
  {
      seq = seq_num;               // 赋值
      seq_num++;
  }
  // seq 在此之后是否被使用？若没有则是死变量
  ```
- **修复**: 确认 `seq` 是否在后续 payload 构造中使用；若未使用则删除，避免混淆。

---

## 修复优先级汇总

| 编号 | 严重程度 | 文件 | 是否必须修复 |
|------|----------|------|-------------|
| S1   | 🔴 严重  | `main.c` / `main.h` | 是 |
| S2   | 🔴 严重  | `mySensor_deal.c` | 是 |
| S3   | 🔴 严重  | `myOutput_deal.c` | 是 |
| M1   | 🟠 中等  | `myOutput_deal.c` | 是 |
| M2   | 🟠 中等  | `myOutput_deal.c` | 是 |
| M3   | 🟠 中等  | `stm32f4xx_it.c` | 确认配置 |
| M4   | 🟠 中等  | `mySensor_deal.c` | 建议优化 |
| L1   | 🟡 轻微  | `protocol_parser.c` | 建议改名 |
| L2   | 🟡 轻微  | `myOutput_deal.c` | 确认后删除 |
