/**
 ******************************************************************************
 * @file    ai_inference.h
 * @brief   AI inference wrapper for CNN V6 sleep posture classification
 * @date    2026-02-25
 ******************************************************************************
 */

#ifndef AI_INFERENCE_H
#define AI_INFERENCE_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

/* 模型配置 (2026-02-25) */
#define AI_INPUT_HEIGHT 22
#define AI_INPUT_WIDTH 32
#define AI_INPUT_SIZE (AI_INPUT_HEIGHT * AI_INPUT_WIDTH)  /* 704 */
#define AI_NUM_CLASSES 3

/* 类别定义 (2026-02-25) */
#define POSTURE_SUPINE 0      /* 仰卧 */
#define POSTURE_LEFT_SIDE 1   /* 左侧卧 */
#define POSTURE_RIGHT_SIDE 2  /* 右侧卧 */

/* 推理结果结构体 (2026-02-25) */
typedef struct {
    uint8_t predicted_class;     /* 预测类别 (0=仰卧, 1=左侧卧, 2=右侧卧) */
    float probabilities[3];      /* 各类别概率 */
    float confidence;            /* 最高概率值 */
} AI_Result_t;

/**
 * @brief 初始化AI模型
 * @return 0=成功, -1=失败
 * @note 在使用推理功能前必须调用一次 (2026-02-25)
 */
int AI_Init(void);

/**
 * @brief 执行AI推理
 * @param sensor_data 输入传感器数据 (22x32=704字节, uint8类型, 0-255范围)
 * @param result 输出推理结果指针
 * @return 0=成功, -1=失败
 * (2026-02-25)
 */
int AI_Run_Inference(const uint8_t *sensor_data, AI_Result_t *result);

/**
 * @brief 将类别ID转换为字符串
 * @param class_id 类别ID (0-2)
 * @return 类别名称字符串
 * (2026-02-25)
 */
const char* AI_Get_Class_Name(uint8_t class_id);

#ifdef __cplusplus
}
#endif

#endif /* AI_INFERENCE_H */
