#ifndef _MYEDGE_AI_APP_H_
#define _MYEDGE_AI_APP_H_

#include "SEGGER_RTT.h"
#include "rtthread.h"
#include "usart.h"
#include "mySensor_deal.h"

/* 传感器矩阵配�?- 22x32 = 704传感器点 (2026-02-24) */
#define SENSOR_ROWS 22
#define SENSOR_COLS 32
#define SENSOR_DATA_SIZE (SENSOR_ROWS * SENSOR_COLS)  /* 704 = 22 * 32 */

/* 左右分割配置 - 每侧22x16 = 352传感器点 (2026-02-24) */
#define SENSOR_HALF_COLS 16
#define SENSOR_HALF_SIZE (SENSOR_ROWS * SENSOR_HALF_COLS)  /* 352 = 22 * 16 */

typedef enum
{
    AI_STATUS_IDLE = 0,  /* 空闲状�?(2026-02-24) */
    AI_STATUS_COMPLETED, /* 完成推理 (2026-02-24) */
    AI_STATUS_ERROR      /* 发生错误 (2026-02-24) */
} ai_status_t;

typedef struct model_T
{
    char result;        /* 结果 观察枚举类型 0 平躺 1 左侧 2 右侧 (2026-02-24) */
    char status;        /* 状�?0 没有运算 1 运算完成 (2026-02-24) */
    float confidence;   /* 结果的置信率 (2026-02-24) */
    float ai_output[3]; /* 结果数组 (2026-02-24) */
} model_t;

extern model_t model;
extern uint8_t Origin_MattressData[704];  /* 22x32矩阵尺寸 (2026-02-24) */

/* 输出变量 (2026-02-24) */
extern uint8_t g_person_count;
extern uint8_t g_posture_0;
extern uint8_t g_posture_1;
/* 本帧双模型冲突标志；姿势值仍保持上次确认结果，不改变现有协议编码。 */
extern uint8_t g_posture_uncertain_0;
extern uint8_t g_posture_uncertain_1;
/* 传感器压力分布是否处于变化中：1=翻身/运动中，0=基本稳定。 */
extern uint8_t g_posture_in_motion;

/* 睡姿变化标志：任意一侧姿势确认变化时置1，发出气囊命令后清0 (2026-08-27) */
extern uint8_t g_posture_changed;

/* 细节分类输出变量 (2026-03-01) */
extern uint8_t g_leg_status_0;          /* 左侧/单人腿部状�?*/
extern uint8_t g_leg_status_1;          /* 右侧腿部状�?*/
extern uint8_t g_butt_regions_0[4];     /* 左侧/单人臀部区域组�?*/
extern uint8_t g_butt_regions_1[4];     /* 右侧臀部区域组�?*/
extern uint8_t g_butt_count_0;          /* 左侧/单人臀部区域数�?*/
extern uint8_t g_butt_count_1;          /* 右侧臀部区域数�?*/

/* ========== BMI和气囊控�?========== (2026-02-25) */

/* BMI类别定义 (2026-02-25) */
typedef enum {
    BMI_UNDERWEIGHT = 0,     /* BMI < 18.5 */
    BMI_NORMAL = 1,          /* BMI 18.5 - 24.9 */
    BMI_OVERWEIGHT = 2,      /* BMI 25.0 - 29.9 */
    BMI_OBESE = 3,           /* BMI 30.0 - 34.9 */
    BMI_SEVERELY_OBESE = 4   /* BMI >= 35.0 */
} BMI_Category;

/* 气囊压力配置 (2026-02-25) */
typedef struct {
    uint8_t shoulder;  /* 肩部气囊 */
    uint8_t waist;     /* 腰部气囊 */
    uint8_t butt[4];   /* 臀部气囊，共4路 */
    uint8_t calf[2];   /* 小腿气囊，共2路 */
} AirbagProfile;

/* 用户BMI信息 (2026-02-25) */
typedef struct {
    uint8_t gender_left;      /* 左床用户性别（协议原始值） */
    uint8_t height_left;      /* 左床用户身高 (cm) */
    uint8_t weight_left;      /* 左床用户体重 (kg) */
    uint8_t softness_left;    /* 左床软硬度偏�?(0-100) */
    uint8_t gender_right;     /* 右床用户性别（协议原始值） */
    uint8_t height_right;     /* 右床用户身高 (cm) */
    uint8_t weight_right;     /* 右床用户体重 (kg) */
    uint8_t softness_right;   /* 右床软硬度偏�?(0-100) */
} UserBMI_Info;

extern UserBMI_Info g_user_bmi;

/* BMI计算和分�?(2026-02-25) */
BMI_Category Get_BMI_Category(uint8_t weight_kg, uint8_t height_cm);

/* 获取气囊压力配置 (2026-02-25) */
void Get_Airbag_Profile(BMI_Category bmi_cat, uint8_t posture, uint8_t softness_pref, uint8_t *airbag_output);

/* 获取默认气囊压力配置 (无BMI信息时使�? (2026-03-01) */
void Get_Default_Airbag_Profile(uint8_t posture, uint8_t *airbag_output);

/* 根据臀部位置调整气囊压�?(2026-03-01) */
void Adjust_Airbag_By_Butt_Position(uint8_t *airbag_output, const uint8_t *butt_regions, uint8_t butt_count, uint8_t is_left_bed, uint8_t posture);

/* ========== 基础工具函数 ========== (2026-02-24) */

/* 计算704个元素的�?*/
uint32_t calc_704_sum(const uint8_t *data);

/* 计算704个元素中非零值的个数 */
uint16_t sensor_number_704(const uint8_t *data);

/* ========== 左右分割函数 ========== (2026-02-24) */

/* 分割22x32矩阵为左右两部分(�?2x16) */
void split_left_right_matrix(const uint8_t *input_data, uint8_t *left_matrix, uint8_t *right_matrix);

/* 计算左半部分(22x16)的压力和 */
uint32_t calc_sum_left_half(const uint8_t *input_data);

/* 计算右半部分(22x16)的压力和 */
uint32_t calc_sum_right_half(const uint8_t *input_data);

/* 计算左半部分(22x16)的非零传感器点数 */
uint16_t count_nonzero_in_left_half(const uint8_t *input_data);

/* 计算右半部分(22x16)的非零传感器点数 */
uint16_t count_nonzero_in_right_half(const uint8_t *input_data);

/* Model�������� - ��������߼� (2026-02-24) */
int Model(const uint8_t *input);

extern uint8_t g_knee_regions_0[4];
extern uint8_t g_knee_regions_1[4];
extern uint8_t g_knee_count_0;
extern uint8_t g_knee_count_1;

#endif /* MYEDGE_AI_APP_H */
