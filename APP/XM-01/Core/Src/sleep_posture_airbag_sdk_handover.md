# SleepPostureAirbagSDK 交接与使用说明

## 1. 交付范围

这个 SDK 只覆盖两块能力：

1. 睡姿识别与相关体态分析
2. 气囊压力配置与控制报文输出

对应到当前工程，核心能力由以下模块组成：

- `myEdge_ai_app.c` / `myEdge_ai_app.h`
- `myOutput_deal.c` / `myOutput_deal.h`
- `myMattress_ctrl.c` / `myMattress_ctrl.h`
- `protocol_parser.h`

## 2. SDK 职责

### 2.1 睡姿算法

输入 22x32、共 704 字节的床垫压力矩阵，输出：

- 人数判断
- 睡姿分类
- 腿部状态判断
- 臀部区域占用
- 膝盖区域推断

睡姿编码约定：

- `0x01`：仰卧
- `0x02`：左侧卧
- `0x03`：右侧卧
- `0xFF`：无效 / 未识别

### 2.2 气囊控制

基于睡姿 + BMI + 偏软/偏硬偏好，生成 9 字节气囊配置：

- 1 字节姿态基准
- 8 字节气囊压力配置

并支持根据臀部占用区域做二次修正。

## 3. 对外接口

| 接口 | 输入 | 输出 | 说明 |
|---|---|---|---|
| `int Model(const uint8_t *input)` | 704 字节压力矩阵 | 返回当前人数 | 主算法入口，会同步更新全局结果 |
| `BMI_Category Get_BMI_Category(uint8_t weight_kg, uint8_t height_cm)` | 体重、身高 | BMI 类别 | 支持偏瘦/正常/超重/肥胖 |
| `void Get_Airbag_Profile(BMI_Category bmi_cat, uint8_t posture, uint8_t softness_pref, uint8_t *airbag_output)` | BMI、睡姿、软硬偏好 | 9 字节气囊配置 | 睡姿无效时输出 `0xFF` |
| `void Get_Default_Airbag_Profile(uint8_t posture, uint8_t *airbag_output)` | 睡姿 | 9 字节气囊配置 | 无 BMI 数据时使用 |
| `void Adjust_Airbag_By_Butt_Position(uint8_t *airbag_output, const uint8_t *butt_regions, uint8_t butt_count, uint8_t is_left_bed, uint8_t posture)` | 气囊配置 + 臀部区域 | 原地修正 | 用于臀部占用后的局部调整 |

## 4. 数据约定

### 4.1 输入矩阵

- 尺寸：`22 x 32`
- 排列：按行展开
- 总长度：`704` 字节

### 4.2 主要输出

算法线程会维护以下结果：

- `g_person_count`
- `g_posture_0`
- `g_posture_1`
- `g_leg_status_0`
- `g_leg_status_1`
- `g_butt_regions_0 / 1`
- `g_butt_count_0 / 1`
- `g_knee_regions_0 / 1`
- `g_knee_count_0 / 1`
- `g_user_bmi`

建议上层只读这些结果，不要直接改写。

### 4.3 腿部状态

腿部状态在内部是姿态相关二分类，上报时会再做一次协议编码。

协议层建议按以下方式理解：

- `0xFF`：无效
- `0x01`：基础正常态
- `0x02`：仰卧分腿
- `0x03`：侧卧抬腿

## 5. 气囊输出格式

`Get_Airbag_Profile()` / `Get_Default_Airbag_Profile()` 的输出长度固定为 9 字节：

| 索引 | 含义 |
|---|---|
| 0 | 头部 |
| 1 | 肩部 |
| 2 | 腰部 |
| 3 | 臀部区 1 |
| 4 | 臀部区 2 |
| 5 | 臀部区 3 |
| 6 | 臀部区 4 |
| 7 | 腰部补位 |
| 8 | 小腿 |

输出范围为 `0~100`。无效姿态时全字节为 `0xFF`。

## 6. 通信协议

当前项目采用统一帧格式：

- 帧头：`A5 A5`
- 版本：`0x01`
- 帧控制位：CRC / ACK / 加密 / 帧类型
- 序号：2 字节
- 时间戳：4 字节
- 负载长度：2 字节
- 负载：变长
- CRC：可选
- 帧尾：`0D 0A`

### 6.1 关键命令

#### `0x30 / 0x17` 用户信息下发

用途：写入左右床 BMI / 软硬偏好。

负载字段：

- `payload[6]`：左侧身高
- `payload[7]`：左侧体重
- `payload[8]`：左侧软硬偏好
- `payload[9]`：右侧身高
- `payload[10]`：右侧体重
- `payload[11]`：右侧软硬偏好

#### `0x02 / 0x10` 状态上报

用途：返回当前姿态、腿部状态、臀部/膝盖区域、气囊配置。

当前项目约定的字段位置：

- `payload[4]`：床位 0 的睡姿
- `payload[5]`：床位 0 的腿部状态
- `payload[6..9]`：床位 0 臀部区域
- `payload[10..13]`：床位 0 膝盖区域
- `payload[14]`：床位 1 的睡姿
- `payload[15]`：床位 1 的腿部状态
- `payload[16..19]`：床位 1 臀部区域
- `payload[20..23]`：床位 1 膝盖区域
- `payload[24..32]`：床位 0 对应气囊配置
- `payload[33..41]`：床位 1 对应气囊配置

## 7. 推荐调用流程

1. 采集 704 字节床垫矩阵。
2. 调用 `Model()` 完成睡姿识别和体态分析。
3. 读取 `g_posture_*`、`g_leg_status_*`、`g_butt_*`、`g_knee_*`。
4. 若有 BMI 信息，调用 `Get_BMI_Category()` + `Get_Airbag_Profile()`。
5. 若臀部区域有效，再调用 `Adjust_Airbag_By_Butt_Position()`。
6. 通过协议层封装 `0x02 / 0x10` 状态帧返回上位机。

## 8. 交接注意事项

- 算法结果依赖床垫矩阵方向，左右床位映射不要在上层随意对调。
- `Model()` 会同步更新全局结果，建议由 AI 线程统一写入，再由通信线程读取。
- 姿态无效或无人时，气囊配置应保持 `0xFF` 或保守默认值。
- BMI 数据缺失时，系统会退回默认气囊配置，不应阻塞主流程。
- 当前接口是“结果驱动”风格，不要求上层理解内部分类细节。

## 9. 建议集成方式

如果你要把它单独打包成 SDK，建议对外只保留三层：

- 感知层：`Model()`
- 控制层：`Get_BMI_Category()` / `Get_Airbag_Profile()` / `Adjust_Airbag_By_Butt_Position()`
- 通信层：协议帧收发与命令解析

这样可以把算法、控制和报文解耦，后续替换模型或调整气囊策略时，不会影响上层协议。
