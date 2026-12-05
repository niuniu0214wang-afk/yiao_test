# Keil MDK 详细配置步骤

## 前提条件
- Keil MDK已安装
- 项目已打开 (`XM-01.uvprojx`)
- TFLite Micro库已下载到 `Middlewares/tensorflow/`

---

## 步骤1: 配置项目选项

### 1.1 打开项目配置
1. 点击工具栏的魔术棒图标 🪄
2. 或者菜单: **Project → Options for Target 'XM-01'**

### 1.2 配置C/C++选项
1. 选择 **C/C++** 选项卡

2. **Include Paths (包含路径)**:
   - 点击右侧的 **...** 按钮
   - 点击 **New (Insert)** 按钮
   - 输入: `..\Middlewares\tensorflow`
   - 点击 **OK**

3. **Define (预定义宏)**:
   - 在 "Define:" 文本框中添加:
   ```
   TF_LITE_STATIC_MEMORY,TF_LITE_DISABLE_X86_NEON
   ```
   - 注意: 用逗号分隔，不要有空格

4. **Misc Controls (其他控制)**:
   - 在 "Misc Controls:" 文本框中添加:
   ```
   --cpp11 --no_rtti --no_exceptions
   ```

5. 点击 **OK** 保存

### 1.3 配置链接器选项
1. 选择 **Linker** 选项卡
2. 在 "Misc Controls:" 中添加:
   ```
   --diag_suppress=L6329
   ```
3. 点击 **OK**

### 1.4 配置堆栈大小
1. 选择 **Target** 选项卡
2. 确保:
   - **Stack Size (R/W Memory)**: 至少 `0x4000` (16KB)
   - **Heap Size (R/W Memory)**: 至少 `0x2000` (8KB)
3. 点击 **OK**

---

## 步骤2: 添加TFLite Micro源文件

### 2.1 创建新的文件组 (可选，推荐)
1. 在 **Project** 窗口中，右键项目名称
2. 选择 **Manage Project Items...**
3. 在 **Groups** 标签中，点击 **New (Insert)**
4. 输入组名: `TFLite_Micro`
5. 点击 **OK**

### 2.2 添加核心文件
1. 右键刚创建的 `TFLite_Micro` 组（或任意现有组）
2. 选择 **Add Existing Files to Group 'TFLite_Micro'...**
3. 导航到: `Middlewares\tensorflow\tensorflow\lite\micro\`
4. 文件类型选择: **C++ Source file (*.cpp, *.cc)**
5. 按住 **Ctrl** 键，多选以下文件:
   - `micro_interpreter.cc`
   - `micro_allocator.cc`
   - `memory_helpers.cc`
   - `micro_log.cc`
   - `micro_profiler.cc`
   - `micro_resource_variable.cc`
   - `micro_utils.cc`
   - `micro_interpreter_context.cc`
   - `micro_interpreter_graph.cc`
6. 点击 **Add**
7. 点击 **Close**

### 2.3 添加系统设置文件
1. 右键 `TFLite_Micro` 组
2. 选择 **Add Existing Files to Group...**
3. 导航到: `Middlewares\tensorflow\tensorflow\lite\micro\cortex_m_generic\`
4. 选择: `system_setup.cc`
5. 点击 **Add**

### 2.4 添加Kernels文件
1. 右键 `TFLite_Micro` 组
2. 选择 **Add Existing Files to Group...**
3. 导航到: `Middlewares\tensorflow\tensorflow\lite\micro\kernels\`
4. 按住 **Ctrl** 键，多选以下文件:
   - `conv.cc`
   - `fully_connected.cc`
   - `pooling.cc`
   - `softmax.cc`
   - `reshape.cc`
   - `quantize.cc`
   - `dequantize.cc`
   - `reduce.cc`
   - `activations.cc`
   - `add.cc`
   - `kernel_util.cc`
5. 点击 **Add**

### 2.5 添加TFLite Core文件
1. 右键 `TFLite_Micro` 组
2. 导航到: `Middlewares\tensorflow\tensorflow\lite\core\api\`
3. 添加:
   - `error_reporter.cc`
   - `flatbuffer_conversions.cc`
   - `tensor_utils.cc`

4. 导航到: `Middlewares\tensorflow\tensorflow\lite\kernels\internal\`
5. 添加: `quantization_util.cc`

6. 导航到: `Middlewares\tensorflow\tensorflow\lite\kernels\`
7. 添加: `kernel_util.cc`

---

## 步骤3: 管理推理文件

### 3.1 排除旧的推理文件
1. 在 **Project** 窗口中找到: `Core\Src\cnn_v6_inference.c`
2. 右键该文件
3. 选择 **Options for File 'cnn_v6_inference.c'**
4. 勾选 **Exclude from Build**
5. 点击 **OK**

### 3.2 添加新的推理文件
1. 确认 `Core\Src\cnn_v6_inference_tflite.c` 在项目中
2. 如果没有:
   - 右键 `Core\Src` 组
   - 选择 **Add Existing Files to Group...**
   - 选择 `cnn_v6_inference_tflite.c`
   - 点击 **Add**

### 3.3 添加测试文件 (可选)
1. 右键 `Core\Src` 组
2. 添加 `cnn_v6_test.c`

---

## 步骤4: 编译项目

### 4.1 清理项目
1. 菜单: **Project → Clean Targets**
2. 等待清理完成

### 4.2 编译项目
1. 点击工具栏的 **Build** 按钮 🔨
2. 或按快捷键: **F7**
3. 或菜单: **Project → Build Target**

### 4.3 等待编译完成
- 首次编译需要 **5-10分钟**（TFLite库较大）
- 观察 **Build Output** 窗口的进度
- 编译成功会显示: **0 Error(s), X Warning(s)**

---

## 步骤5: 验证编译结果

### 5.1 检查编译输出
在 **Build Output** 窗口中，应该看到:
```
compiling micro_interpreter.cc...
compiling micro_allocator.cc...
...
linking...
Program Size: Code=XXXXX RO-data=XXXXX RW-data=XXXXX ZI-data=XXXXX
```

### 5.2 检查程序大小
- **Code**: 应该在 200-250KB 左右
- **RO-data**: 应该在 100-150KB 左右（包含TFLite模型）
- 如果超过512KB，需要优化

---

## 常见问题

### Q1: 找不到 "Add Existing Files to Group"
**A**:
- 确保右键点击的是组名（文件夹图标），不是文件
- 或者使用菜单: **Project → Manage → Components, Environment, Books...**

### Q2: 编译错误 "cannot open source input file"
**A**:
- 检查包含路径是否正确: `..\Middlewares\tensorflow`
- 确保路径使用反斜杠 `\` (Windows)

### Q3: 链接错误 "undefined reference to..."
**A**:
- 确保所有必需的.cc文件都已添加
- 检查是否遗漏了某些文件

### Q4: 编译警告太多
**A**:
- 这是正常的，TFLite库会产生一些警告
- 只要没有错误，可以忽略警告

### Q5: 内存不足
**A**:
- 在 `cnn_v6_inference_tflite.c` 中找到:
  ```c
  #define TENSOR_ARENA_SIZE (100 * 1024)
  ```
- 改为:
  ```c
  #define TENSOR_ARENA_SIZE (80 * 1024)  // 减小到80KB
  ```

---

## 下一步

编译成功后:
1. 下载程序到STM32
2. 在 `main.c` 中调用 `run_all_tests()` 测试功能
3. 查看RTT输出或串口输出验证结果

---

## 需要帮助?

- 查看 `TFLITE_INTEGRATION_GUIDE.md` 获取更多详细信息
- 查看 `tflite_keil_config.txt` 获取配置摘要

---

**创建日期**: 2026-02-24
**适用版本**: Keil MDK 5.x
