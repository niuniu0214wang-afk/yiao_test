/**
 ******************************************************************************
 * @file    ai_inference.c
 * @brief   AI inference wrapper implementation
 * @date    2026-02-25
 ******************************************************************************
 */

#include "ai_inference.h"
#include "cnn_v1.h"
#include "cnn_v1_data.h"

/* AI模型句柄和缓冲区 (2026-02-25) */
static ai_handle network = AI_HANDLE_NULL;

/* 内存分配 (2026-02-25) */
static ai_u8 activations[AI_CNN_V1_DATA_ACTIVATIONS_SIZE];
static float input_data[AI_CNN_V1_IN_1_SIZE];    /* 704 floats (22x32) */
static float output_data[AI_CNN_V1_OUT_1_SIZE];  /* 3 floats */

/* 初始化标志 (2026-02-25) */
static uint8_t ai_initialized = 0;

/* 类别名称 (2026-02-25) */
static const char* class_names[AI_NUM_CLASSES] = {
    "Supine",      /* 0: Supine (仰卧) */
    "Left",        /* 1: Left side (左侧卧) */
    "Right"        /* 2: Right side (右侧卧) */
};

/**
 * @brief 初始化AI模型
 * @return 0=成功, -1=失败
 * (2026-02-25)
 */
int AI_Init(void)
{
    ai_error err;
    const ai_handle act_addr[] = { activations };
    const ai_handle wt_addr[] = { ai_cnn_v1_data_weights_get() };

    /* 检查是否已经初始化 (2026-02-25) */
    if (ai_initialized) {
        return 0;
    }

    /* 创建并初始化网络 (2026-02-25) */
    err = ai_cnn_v1_create_and_init(&network, act_addr, wt_addr);
    if (err.type != AI_ERROR_NONE) {
        return -1;
    }

    ai_initialized = 1;
    return 0;
}

/**
 * @brief 执行AI推理
 * @param sensor_data 输入传感器数据 (704字节, uint8类型, 0-255范围)
 * @param result 输出推理结果指针
 * @return 0=成功, -1=失败
 * (2026-02-25)
 */
int AI_Run_Inference(const uint8_t *sensor_data, AI_Result_t *result)
{
    ai_i32 batch;
    int i;
    ai_buffer *ai_input_ptr;
    ai_buffer *ai_output_ptr;

    /* 参数检查 (2026-02-25) */
    if (!sensor_data || !result) {
        return -1;
    }

    /* 检查初始化状态 (2026-02-25) */
    if (!ai_initialized) {
        return -1;
    }

    /* 数据预处理: 将uint8 (0-255) 转换为float (0.0-1.0) (2026-02-25) */
    for (i = 0; i < AI_INPUT_SIZE; i++) {
        input_data[i] = (float)sensor_data[i] / 255.0f;
    }

    /* 获取输入输出缓冲区 (2026-02-25) */
    ai_input_ptr = ai_cnn_v1_inputs_get(network, NULL);
    ai_output_ptr = ai_cnn_v1_outputs_get(network, NULL);

    if (!ai_input_ptr || !ai_output_ptr) {
        return -1;
    }

    /* 设置输入数据 (2026-02-25) */
    ai_input_ptr->data = AI_HANDLE_PTR(input_data);
    ai_output_ptr->data = AI_HANDLE_PTR(output_data);

    /* 执行推理 (2026-02-25) */
    batch = ai_cnn_v1_run(network, ai_input_ptr, ai_output_ptr);
    if (batch != 1) {
        return -1;
    }

    /* 复制输出概率 (2026-02-25) */
    for (i = 0; i < AI_NUM_CLASSES; i++) {
        result->probabilities[i] = output_data[i];
    }

    /* 找到最大概率的类别 (2026-02-25) */
    result->predicted_class = 0;
    result->confidence = output_data[0];
    for (i = 1; i < AI_NUM_CLASSES; i++) {
        if (output_data[i] > result->confidence) {
            result->predicted_class = i;
            result->confidence = output_data[i];
        }
    }

    return 0;
}

/**
 * @brief 将类别ID转换为字符串
 * @param class_id 类别ID (0-2)
 * @return 类别名称字符串
 * (2026-02-25)
 */
const char* AI_Get_Class_Name(uint8_t class_id)
{
    if (class_id >= AI_NUM_CLASSES) {
        return "Unknown";
    }
    return class_names[class_id];
}
