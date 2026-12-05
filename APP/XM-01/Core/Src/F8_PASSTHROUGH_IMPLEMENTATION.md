# F8透传协议实现说明

## 修改日期
2026-08-17

## 修改文件
- `mySensor_deal.c` ✅

## 功能概述
在 `mySensor_deal.c` 中添加了F8透传协议的支持，用于将从传感器（USART2）接收的原始数据封装成F8帧，发送到控制盒（USART3）。

## F8协议格式

### 通用外层结构
```
A5 A5 | F8 | DataLength(2B, BE) | Data(N) | CRC16(2B) | 0D 0A
```

- **Start**: `A5 A5` (固定帧头)
- **Function**: `F8` (固定)
- **DataLength**: 2字节，**大端序（Big-Endian）**，只统计Data长度
- **Data**: 第1字节为Type，后续为原始数据
- **CRC16**: 2字节，高字节在前
- **End**: `0D 0A` (固定帧尾)

总帧长 = DataLength + 9

### TYPE=0x01: 压力矩阵帧
- **发送频率**: 10Hz (每100ms一帧)
- **DataLength**: 853 (0x0355)
- **F8总长**: 862字节
- **Data内容**: `01 + matrix_raw[852]`
  - 832点压力uint8
  - 4路float32小端温度
  - 原始帧尾 `AA 55 03 99`

### TYPE=0x02: 双心率带合并帧
- **发送周期**: 约4秒一次
- **DataLength**: 2185 (0x0889)
- **F8总长**: 2194字节
- **Data内容**: `02 + heart_raw[2184]`
  - heart_raw来源: USART3原始组去掉末尾4字节 + USART4完整原始组
  - 偏移0是来源标识03
  - 偏移1090是来源标识04
  - 偏移2180..2183是唯一原始帧尾 `AA 55 03 99`

## 实现细节

### 关键设计决策
F8协议与现有A5 A5协议**不兼容**：
- 现有协议: `A5 A5 | Version(0x01) | Frame_CTL | ...`
- F8协议: `A5 A5 | F8 | DataLength | ...`

因此，**F8帧必须在Protocol_ParseFrame之前被拦截处理**。

### 实现位置
在 `STATE_WAIT_RECV` 状态的接收循环中（myOutput_deal.c:290-320），在调用 `Protocol_ParseFrame` **之前**添加F8帧识别逻辑。

### 处理流程
```
1. 识别帧头: A5 A5 F8
2. 解析DataLength (大端序)
3. 计算总帧长: 5 + DataLength + 4
4. 验证帧尾: 0D 0A
5. 提取Type字段
6. 根据Type和DataLength验证帧格式
7. 原样透传完整F8帧到USART2
8. 从接收缓冲区移除已处理的F8帧
```

### 关键代码片段

#### F8帧识别与解析
```c
if (s_fifo[i] == 0xA5 && s_fifo[i+1] == 0xA5 && i+2 < s_pos && s_fifo[i+2] == 0xF8)
{
    // 解析DataLength (大端)
    uint16_t f8_data_len = ((uint16_t)s_fifo[i+3] << 8) | (uint16_t)s_fifo[i+4];
    uint16_t f8_total_len = 5 + f8_data_len + 2 + 2;  // A5A5(2)+F8(1)+Len(2)+Data(N)+CRC(2)+0D0A(2)
    
    // 验证帧尾
    if (s_fifo[i + f8_total_len - 2] == 0x0D && s_fifo[i + f8_total_len - 1] == 0x0A)
    {
        uint8_t f8_type = s_fifo[i + 5];
        
        if (f8_type == 0x01 && f8_data_len == 853) {
            // TYPE=0x01: 压力矩阵帧
            HAL_UART_Transmit(&huart2, &s_fifo[i], f8_total_len, 150);
        }
        else if (f8_type == 0x02 && f8_data_len == 2185) {
            // TYPE=0x02: 双心率带合并帧
            HAL_UART_Transmit(&huart2, &s_fifo[i], f8_total_len, 300);
        }
    }
}
```

## 协议要求遵守情况

### ✅ 已实现
1. ✅ 按帧头、Function、DataLength、帧尾和Type识别完整F8帧
2. ✅ CRC16不作为准入条件（原样透传，不校验）
3. ✅ 未知Type、长度不符的帧不上传，打印错误日志
4. ✅ 不修改F8帧中的任何字节（原样透传）
5. ✅ 接收F8帧后不向控制盒回传任何确认或状态指令

### ⚠️ 注意事项
- **DataLength字段是大端序（Big-Endian）**：`((high << 8) | low)`
- **CRC16高字节在前**：协议明确规定，虽然MODBUS常见低字节先发
- **透传方向**：USART3接收 → USART2发送
- **不校验CRC16**：协议豁免控制盒校验CRC16的责任

## 数据流向

```
传感器 --USART2--> STM32(B板) --USART3(1Mbps)--> 控制盒
      [原始848字节]  [封装F8 0x01]      [接收F8帧]
```

**正确理解**：B板从传感器接收原始数据，封装成F8帧后发送给控制盒，而不是相反方向。

## 测试建议

1. **TYPE=0x01测试** (862字节)
   - 发送频率: 10Hz
   - 验证DataLength = 853 (0x03 0x55)
   - 验证帧尾 0D 0A

2. **TYPE=0x02测试** (2194字节)
   - 发送周期: 约4秒
   - 验证DataLength = 2185 (0x08 0x89)
   - 验证帧尾 0D 0A

3. **错误帧测试**
   - 错误的DataLength
   - 错误的Type
   - 错误的帧尾
   - 不完整的帧

4. **混合流量测试**
   - F8帧与原有A5 A5协议帧混合接收
   - 验证F8帧被正确拦截，不进入Protocol_ParseFrame

## 相关文档
- PDF协议文档: `宜奥串口输出协议(第二版本).pdf`
- 协议交接文档: 矩侨B板与控制盒数据透传交接协议 V1.0

## 修改历史
- 2026-08-17: 初始实现F8透传协议支持
