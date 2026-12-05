# F8 TYPE=0x01 透传协议实现总结

## 修改日期
2026-08-17

## 修改文件
✅ **mySensor_deal.c** - 已完成F8 TYPE=0x01封装实现

## 实现概述

在 `mySensor_deal.c` 中实现了将传感器原始帧（848字节）封装成F8 TYPE=0x01协议帧，发送到控制盒。

## 数据流向

```
传感器 --USART2--> STM32(B板) --USART3(1Mbps)--> 控制盒
      [原始848字节]  [封装F8 0x01]      [接收862字节F8帧]
```

## F8 TYPE=0x01 帧结构

### 帧格式
```
A5 A5 | F8 | DataLength(2B,BE) | TYPE | matrix_raw[852] | CRC16(2B) | 0D 0A
```

### 字段详情
| 偏移 | 长度 | 字段 | 值/说明 |
|------|------|------|---------|
| 0 | 2 | Start | `A5 A5` (固定帧头) |
| 2 | 1 | Function | `F8` (固定) |
| 3 | 2 | DataLength | `0x03 0x55` (853，大端序) |
| 5 | 1 | TYPE | `0x01` (压力矩阵帧) |
| 6 | 852 | matrix_raw | 848字节原始数据 + 4字节帧尾(`AA 55 03 99`) |
| 858 | 2 | CRC16 | MODBUS-CRC16，高字节在前 |
| 860 | 2 | End | `0D 0A` (固定帧尾) |

**总长度**: 862字节

### matrix_raw[852] 内容
- **832字节**: 压力传感器uint8数据（26x32矩阵）
- **16字节**: 4路float32小端温度数据
- **4字节**: 原始帧尾 `AA 55 03 99`

## 代码实现位置

**文件**: `mySensor_deal.c`  
**函数**: `sensor_thread_entry()`  
**行号**: 179-210

### 关键代码逻辑

```c
/* 1. 构建F8帧头 */
static uint8_t f8_frame_01[862];  /* static避免栈溢出 */
f8_frame_01[0] = 0xA5;
f8_frame_01[1] = 0xA5;
f8_frame_01[2] = 0xF8;
f8_frame_01[3] = (853 >> 8) & 0xFF;  /* DataLength高字节 = 0x03 */
f8_frame_01[4] = 853 & 0xFF;         /* DataLength低字节 = 0x55 */
f8_frame_01[5] = 0x01;               /* TYPE=0x01 */

/* 2. 拷贝matrix_raw[852] */
rt_memcpy(&f8_frame_01[6], Origin_MattressData_Resize, 848);    /* 848字节数据 */
rt_memcpy(&f8_frame_01[854], FRAME_HEADER, 4);                  /* AA 55 03 99 */

/* 3. 计算CRC16 (MODBUS, 反射多项式0xA001) */
uint16_t crc16 = 0xFFFF;
for (int j = 2; j < 858; j++) {  /* 从F8到Data结束 */
    crc16 ^= f8_frame_01[j];
    for (int k = 0; k < 8; k++) {
        if (crc16 & 0x0001) {
            crc16 = (crc16 >> 1) ^ 0xA001;
        } else {
            crc16 >>= 1;
        }
    }
}
f8_frame_01[858] = (crc16 >> 8) & 0xFF;  /* CRC高字节在前 */
f8_frame_01[859] = crc16 & 0xFF;         /* CRC低字节 */

/* 4. 添加帧尾 */
f8_frame_01[860] = 0x0D;
f8_frame_01[861] = 0x0A;

/* 5. 发送到USART3 (控制盒) */
HAL_UART_Transmit(&huart3, f8_frame_01, 862, 120);
```

## 技术要点

### 1. DataLength 大端序
- PDF协议明确要求DataLength为大端序（Big-Endian）
- 高字节在前：`(data_len >> 8) & 0xFF`
- 低字节在后：`data_len & 0xFF`

### 2. CRC16 计算
- **算法**: MODBUS CRC16
- **初始值**: 0xFFFF
- **多项式**: 0xA001 (反射多项式)
- **XorOut**: 0x0000
- **计算范围**: F8 + DataLength(2B) + Data(853B)，不包含帧头`A5 A5`、CRC字段和帧尾`0D 0A`
- **字节序**: CRC高字节在前，低字节在后（与常见MODBUS不同）

### 3. 栈溢出防护
使用 `static uint8_t f8_frame_01[862]` 避免在RTOS线程栈上分配大数组导致栈溢出

### 4. 发送频率
- **10Hz** (每100ms一帧)
- 与传感器原始数据接收频率一致

## F8 TYPE=0x02 状态

**未实现** - 等待双路心率数据源确认

根据PDF协议，TYPE=0x02需要：
- **heart_raw[2184]**: 
  - USART3数据1090字节（去掉末尾4字节）
  - USART4数据1090字节（完整）
  - 帧尾4字节 `AA 55 03 99`

当前代码只处理了USART2接收的特殊帧（1090+4字节），缺少USART4的数据接收逻辑。

**临时方案**: 特殊帧继续透传原始格式（1094字节），不封装F8帧

## 协议要求遵守情况

### ✅ 已实现
1. ✅ 帧格式: `A5 A5 | F8 | DataLen(2B,BE) | Data(N) | CRC16(2B) | 0D 0A`
2. ✅ DataLength大端序
3. ✅ TYPE=0x01字段正确
4. ✅ matrix_raw[852]内容正确（848+4字节）
5. ✅ CRC16计算范围和算法正确
6. ✅ CRC16高字节在前
7. ✅ 发送频率10Hz

### ⚠️ 待确认
1. ⚠️ TYPE=0x02双路心率数据来源
2. ⚠️ USART4接收逻辑（如果需要）

## 测试建议

### 1. 基本功能测试
- 连接传感器到USART2，控制盒到USART3
- 验证控制盒接收到862字节F8帧
- 检查帧头 `A5 A5 F8`
- 检查DataLength `03 55` (大端)
- 检查TYPE `01`
- 检查帧尾 `0D 0A`

### 2. CRC16校验测试
在控制盒侧实现CRC16校验（可选，协议豁免）：
```python
def calc_crc16(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            if crc & 0x0001:
                crc = (crc >> 1) ^ 0xA001
            else:
                crc >>= 1
    return crc

# 计算范围: F8 + DataLen(2B) + Data(853B)
data = frame[2:858]  # 从F8到Data结束
crc_calc = calc_crc16(data)
crc_recv = (frame[858] << 8) | frame[859]
assert crc_calc == crc_recv
```

### 3. 频率测试
- 验证发送频率为10Hz（每100ms一帧）
- 使用示波器或逻辑分析仪测量帧间隔

### 4. 长时间稳定性测试
- 持续运行24小时
- 检查是否有丢帧、错帧、栈溢出等问题

## 相关文档
- **PDF协议**: `宜奥串口输出协议(第二版本).pdf`
- **交接协议**: `矩侨B板与控制盒数据透传交接协议V1.0.pdf`
- **实现细节**: `F8_PASSTHROUGH_IMPLEMENTATION.md`

## 修改历史
- 2026-08-17: 完成F8 TYPE=0x01封装实现
