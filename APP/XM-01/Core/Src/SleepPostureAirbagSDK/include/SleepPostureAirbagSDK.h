#ifndef SLEEP_POSTURE_AIRBAG_SDK_H
#define SLEEP_POSTURE_AIRBAG_SDK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SPAS_SENSOR_ROWS 22
#define SPAS_SENSOR_COLS 32
#define SPAS_SENSOR_DATA_SIZE (SPAS_SENSOR_ROWS * SPAS_SENSOR_COLS)
#define SPAS_SENSOR_HALF_COLS 16
#define SPAS_SENSOR_HALF_SIZE (SPAS_SENSOR_ROWS * SPAS_SENSOR_HALF_COLS)

typedef enum
{
    SPAS_AI_STATUS_IDLE = 0,
    SPAS_AI_STATUS_COMPLETED,
    SPAS_AI_STATUS_ERROR
} SPAS_AI_Status;

typedef enum
{
    SPAS_BMI_UNDERWEIGHT = 0,
    SPAS_BMI_NORMAL = 1,
    SPAS_BMI_OVERWEIGHT = 2,
    SPAS_BMI_OBESE = 3,
    SPAS_BMI_SEVERELY_OBESE = 4
} SPAS_BMI_Category;

typedef struct
{
    uint8_t result;
    uint8_t status;
    float confidence;
    float ai_output[3];
} SPAS_ModelResult;

typedef struct
{
    uint8_t shoulder;
    uint8_t back;
    uint8_t waist_knee;
    uint8_t butt_legs[6];
} SPAS_AirbagProfile;

typedef struct
{
    uint8_t gender_left;
    uint8_t height_left;
    uint8_t weight_left;
    uint8_t softness_left;
    uint8_t gender_right;
    uint8_t height_right;
    uint8_t weight_right;
    uint8_t softness_right;
} SPAS_UserBMIInfo;

extern SPAS_ModelResult spas_model;
extern uint8_t spas_person_count;
extern uint8_t spas_posture_0;
extern uint8_t spas_posture_1;
extern uint8_t spas_leg_status_0;
extern uint8_t spas_leg_status_1;
extern uint8_t spas_butt_regions_0[4];
extern uint8_t spas_butt_regions_1[4];
extern uint8_t spas_butt_count_0;
extern uint8_t spas_butt_count_1;
extern uint8_t spas_knee_regions_0[4];
extern uint8_t spas_knee_regions_1[4];
extern uint8_t spas_knee_count_0;
extern uint8_t spas_knee_count_1;
extern SPAS_UserBMIInfo spas_user_bmi;

SPAS_BMI_Category SPAS_GetBMICategory(uint8_t weight_kg, uint8_t height_cm);
void SPAS_GetAirbagProfile(SPAS_BMI_Category bmi_cat, uint8_t posture, uint8_t softness_pref, uint8_t *airbag_output);
void SPAS_GetDefaultAirbagProfile(uint8_t posture, uint8_t *airbag_output);
void SPAS_AdjustAirbagByButtPosition(uint8_t *airbag_output, const uint8_t *butt_regions, uint8_t butt_count, uint8_t is_left_bed, uint8_t posture);
int SPAS_Model(const uint8_t *input);

#ifdef __cplusplus
}
#endif

#endif

