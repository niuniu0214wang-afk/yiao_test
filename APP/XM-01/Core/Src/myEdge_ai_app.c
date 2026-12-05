#include "myEdge_ai_app.h"
#include "posture_svm_rbf_classifier.h"  /* 7维矩特征 + LR主判定 + SVM-RBF复核 */
#include "SEGGER_RTT.h"
#include <stdint.h>
/* 单人/双人姿势推理使用同一7维特征；双模型冲突时保持上次确认姿势。 */

#define AI_THREAD_STACK_SIZE (1024 * 10)  /* AI线程栈大小 (2026-03-30) */

/* 睡姿联调日志统一入口（SEGGER RTT Channel 0）。 */
#define POST_LOG(fmt, ...) SEGGER_RTT_printf(0, "[POST] " fmt "\r\n", ##__VA_ARGS__)

/* 人数识别参数 - 行级特征检测 (2026-09-04)
 * 用最大连续有效行数 + 3行压力集中度替代绝对压力阈值，不受体重影响 */
#define PERSON_CALIB_FRAMES        20  /* 启动校准帧数 (约2秒@10Hz) (2026-08-08) */
#define PERSON_DETECT_MARGIN       4   /* 基线均值余量，保留用于avg粗筛 */
#define PERSON_ROW_ACTIVE_MIN      3   /* 单行中激活格数≥此值才算有效行 */
#define PERSON_CONSEC_ROWS_MIN     13  /* 放宽最大连续有效行数阈值，覆盖当前人体数据 */
#define PERSON_TOP3_FRAC_MAX       30  /* 覆盖较短时使用严格集中度阈值 */
#define PERSON_LONG_ROWS_MIN       17  /* 只有更长的覆盖才允许瘦人放宽 */
#define PERSON_THIN_TOP3_FRAC_MAX  33  /* 瘦人适度放宽，避免过度接受局部压力 */
#define PERSON_VOTE_WINDOW         5   /* 时间投票窗口帧数 (2026-08-08) */
#define PERSON_VOTE_THRESHOLD      4   /* 判定有人所需最小票数(4/5多数票) (2026-08-08) */
#define PERSON_LEAVE_FRAMES       50   /* 已有人时连续无压力约5秒，才确认离床（约10Hz） */
#define PERSON_INVALID_SHAPE_LEAVE_FRAMES 50 /* 形状异常也按约5秒谨慎确认离床（约10Hz） */
/* 睡姿EMA平滑参数 (2026-03-25) */
#define POSTURE_EMA_ALPHA        0.15f  /* EMA平滑系数，有效窗口约7帧推理结果 */
#define POSTURE_STABLE_THRESHOLD 5      /* 姿势稳定确认所需连续帧数 */
#define MOTION_DIFF_AVG_ENTER    2u     /* 进入运动的平均变化阈值 */
#define MOTION_DIFF_AVG_EXIT     1u     /* 平均变化低于该值才计为稳定 */
#define MOTION_CHANGED_MIN       12u    /* 至少20个传感器点变化，过滤单点噪声 */
#define MOTION_CHANGED_EXIT      8u     /* 稳定时变化点少于8个 */
#define MOTION_ENTER_FRAMES      2u     /* 连续满足运动条件的帧数，才进入运动状态 */
#define MOTION_STABLE_FRAMES     4u     /* 连续稳定帧数达到该值：退出运动状态 */

/* 静态分配线程控制块和栈，不再依赖堆 (2026-07-27) */
static struct rt_thread ai_thread;
static rt_uint8_t ai_thread_stack[AI_THREAD_STACK_SIZE];

/* 输出变量 (2026-02-24) */
static uint8_t s_person_count;
static uint8_t s_posture_0 = 0xFF;
static uint8_t s_posture_1 = 0xFF;
static uint8_t s_leg_status_0;
static uint8_t s_leg_status_1;

/* 臀部区域检测输出变量 (2026-03-25) */
static uint8_t s_butt_regions_0[4];
static uint8_t s_butt_regions_1[4];
static uint8_t s_butt_count_0;
static uint8_t s_butt_count_1;
static uint8_t s_knee_regions_0[4];
static uint8_t s_knee_regions_1[4];
static uint8_t s_knee_count_0;
static uint8_t s_knee_count_1;

/* 人数识别时间投票缓冲区 (2026-03-14) */
static uint8_t s_vote_buf_left[PERSON_VOTE_WINDOW];
static uint8_t s_vote_buf_right[PERSON_VOTE_WINDOW];
static uint8_t s_vote_index = 0;
static uint8_t s_leave_count_left = 0;
static uint8_t s_leave_count_right = 0;

/* 自适应基线校准状态 (2026-03-14) */
#if 0 /* 暂停启动基线采集；恢复时与下方校准逻辑一同启用。 */
static uint8_t  s_calib_done        = 0;   /* 校准完成标志 */
static uint8_t  s_calib_count       = 0;   /* 已采集校准帧数 */
static uint32_t s_calib_sum_left    = 0;   /* 校准期间左侧均值累加 */
static uint32_t s_calib_sum_right   = 0;   /* 校准期间右侧均值累加 */
static uint32_t s_calib_col_left    = 0;   /* 左半列峰值累加 (2026-03-21) */
static uint32_t s_calib_col_right   = 0;   /* 右半列峰值累加 (2026-03-21) */
#endif
static uint16_t s_threshold_left    = 10;  /* 左侧检测阈值(校准前使用保守默认值) */
static uint16_t s_threshold_right   = 10;  /* 右半阈值(校准前使用默认值) */
//static uint16_t s_column_base_left  = 0;   /* 左半列基线 (2026-03-21) */
//static uint16_t s_column_base_right = 0;   /* 右半列基线 (2026-03-21) */  /* 右侧检测阈值(校准前使用保守默认值) */

/* 睡姿EMA平滑状态 - 跨帧持久化 (2026-03-25) */
static float   s_posture_ema_0[3]     = {0.0f, 0.0f, 0.0f};  /* 左侧/单人EMA概率 */
static float   s_posture_ema_1[3]     = {0.0f, 0.0f, 0.0f};  /* 右侧EMA概率 */
static uint8_t s_posture_pending_0    = 0xFF;  /* 左侧待确认姿势argmax */
static uint8_t s_posture_pending_1    = 0xFF;  /* 右侧待确认姿势argmax */
static uint8_t s_posture_stable_cnt_0 = 0;     /* 左侧连续稳定帧计数 */
static uint8_t s_posture_stable_cnt_1 = 0;     /* 右侧连续稳定帧计数 */
static uint8_t s_prev_left_person     = 0;     /* 上帧左侧有人标志 */
static uint8_t s_prev_right_person    = 0;     /* 上帧右侧有人标志 */
static uint8_t s_left_has_person      = 0;     /* 当前确认的左侧占用状态 */
static uint8_t s_right_has_person     = 0;     /* 当前确认的右侧占用状态 */

/* 细节分类输出变量已移除，仅保留姿势输�?(2026-03-13) */

uint8_t g_person_count = 0;
uint8_t g_posture_0 = 0xFF;
uint8_t g_posture_1 = 0xFF;

/* 睡姿变化标志：任意一侧姿势发生确认变化时置1，发出气囊命令后由调用方清0 (2026-08-27) */
uint8_t g_posture_changed = 0;
uint8_t g_posture_uncertain_0 = 0;
uint8_t g_posture_uncertain_1 = 0;
uint8_t g_posture_in_motion = 0;

/* 相邻帧压力分布，用于识别翻身过程中的动态变化。 */
static uint8_t s_motion_prev_frame[704];
static uint8_t s_motion_prev_valid = 0;
static uint8_t s_motion_enter_count = 0;
static uint8_t s_motion_stable_count = 0;

/* 细节分类全局变量 - 暂时保留定义，值固定为无效，待细节模型恢复后启用 (2026-03-13) */
uint8_t g_leg_status_0 = 0xFF;
uint8_t g_leg_status_1 = 0xFF;
uint8_t g_butt_regions_0[4] = {0, 0, 0, 0};
uint8_t g_butt_regions_1[4] = {0, 0, 0, 0};
uint8_t g_butt_count_0 = 0;
uint8_t g_butt_count_1 = 0;
uint8_t g_knee_regions_0[4] = {0, 0, 0, 0};
uint8_t g_knee_regions_1[4] = {0, 0, 0, 0};
uint8_t g_knee_count_0 = 0;
uint8_t g_knee_count_1 = 0;

/* 用户BMI信息 (2026-02-25) */
UserBMI_Info g_user_bmi = {0};

model_t model;

/* ========== 基础工具函数 ========== (2026-02-24) */

uint32_t calc_704_sum(const uint8_t *data)
{
    uint32_t sum = 0;
    uint16_t i;
    for (i = 0; i < 704; i++)
    {
        sum += data[i];
    }
    return sum;
}

uint16_t sensor_number_704(const uint8_t *data)
{
    uint16_t count = 0;
    uint16_t i;
    for (i = 0; i < 704; i++)
    {
        if (data[i] != 0)
        {
            count++;
        }
    }
    return count;
}

/* ========== 左右分割函数 ========== (2026-02-24) */

void split_left_right_matrix(const uint8_t *input_data, uint8_t *left_matrix, uint8_t *right_matrix)
{
    int row, col;
    for (row = 0; row < SENSOR_ROWS; row++)
    {
        for (col = 0; col < SENSOR_HALF_COLS; col++)
        {
            left_matrix[row * SENSOR_HALF_COLS + col] = input_data[row * SENSOR_COLS + col];
            right_matrix[row * SENSOR_HALF_COLS + col] = input_data[row * SENSOR_COLS + (col + SENSOR_HALF_COLS)];
        }
    }
}

/* 半区列和最大值计�?(2026-03-21) */
uint16_t calc_max_column_left(const uint8_t *input_data)
{
    uint32_t col_sum[SENSOR_HALF_COLS] = {0};
    uint32_t max_val = 0;
    int row, col;
    for (row = 0; row < SENSOR_ROWS; row++)
    {
        for (col = 0; col < SENSOR_HALF_COLS; col++)
        {
            col_sum[col] += input_data[row * SENSOR_COLS + col];
        }
    }
    for (col = 0; col < SENSOR_HALF_COLS; col++)
    {
        if (col_sum[col] > max_val)
        {
            max_val = col_sum[col];
        }
    }
    if (max_val > 0xFFFF)
    {
        max_val = 0xFFFF;
    }
    return (uint16_t)max_val;
}

uint16_t calc_max_column_right(const uint8_t *input_data)
{
    uint32_t col_sum[SENSOR_HALF_COLS] = {0};
    uint32_t max_val = 0;
    int row, col;
    for (row = 0; row < SENSOR_ROWS; row++)
    {
        for (col = 0; col < SENSOR_HALF_COLS; col++)
        {
            col_sum[col] += input_data[row * SENSOR_COLS + (col + SENSOR_HALF_COLS)];
        }
    }
    for (col = 0; col < SENSOR_HALF_COLS; col++)
    {
        if (col_sum[col] > max_val)
        {
            max_val = col_sum[col];
        }
    }
    if (max_val > 0xFFFF)
    {
        max_val = 0xFFFF;
    }
    return (uint16_t)max_val;
}

uint32_t calc_sum_left_half(const uint8_t *input_data)
{
    uint32_t sum = 0;
    int row, col;
    for (row = 0; row < SENSOR_ROWS; row++)
        for (col = 0; col < SENSOR_HALF_COLS; col++)
            sum += input_data[row * SENSOR_COLS + col];
    return sum;
}

uint32_t calc_sum_right_half(const uint8_t *input_data)
{
    uint32_t sum = 0;
    int row, col;
    for (row = 0; row < SENSOR_ROWS; row++)
        for (col = SENSOR_HALF_COLS; col < SENSOR_COLS; col++)
            sum += input_data[row * SENSOR_COLS + col];
    return sum;
}

uint16_t count_nonzero_in_left_half(const uint8_t *input_data)
{
    uint16_t count = 0;
    int row, col;
    for (row = 0; row < SENSOR_ROWS; row++)
        for (col = 0; col < SENSOR_HALF_COLS; col++)
            if (input_data[row * SENSOR_COLS + col] != 0) count++;
    return count;
}

uint16_t count_nonzero_in_right_half(const uint8_t *input_data)
{
    uint16_t count = 0;
    int row, col;
    for (row = 0; row < SENSOR_ROWS; row++)
        for (col = SENSOR_HALF_COLS; col < SENSOR_COLS; col++)
            if (input_data[row * SENSOR_COLS + col] != 0) count++;
    return count;
}

/* 计算指定半床的最大连续有效行数。
 * 人体压力通常沿床长方向连续分布，手压则只覆盖少数行。 */
static uint8_t calc_half_max_consec_rows(const uint8_t *input_data, uint8_t is_left_bed)
{
    uint8_t max_c = 0, cur_c = 0;
    int row, col, cnt;
    int col_begin = is_left_bed ? 0 : SENSOR_HALF_COLS;
    int col_end = col_begin + SENSOR_HALF_COLS;
    for (row = 0; row < SENSOR_ROWS; row++)
    {
        cnt = 0;
        for (col = col_begin; col < col_end; col++)
            if (input_data[row * SENSOR_COLS + col] != 0) cnt++;
        if (cnt >= PERSON_ROW_ACTIVE_MIN)
        {
            cur_c++;
            if (cur_c > max_c) max_c = cur_c;
        }
        else
        {
            cur_c = 0;
        }
    }
    return max_c;
}

/* 计算指定半床 top3 行压力占比 × 100（整数，0–100）
 * top3_frac_x100 = 压力最大的3行之和 * 100 / 该半床总压力
 * 有人在床：均匀分布，P95 ≈ 24；手压：集中，P5 ≈ 30 (2026-09-04) */
static uint8_t calc_half_top3_row_frac_x100(const uint8_t *input_data, uint8_t is_left_bed)
{
    uint32_t row_sum[SENSOR_ROWS];
    uint32_t total = 0;
    uint32_t top[3] = {0, 0, 0};
    int row, col;
    int col_begin = is_left_bed ? 0 : SENSOR_HALF_COLS;
    int col_end = col_begin + SENSOR_HALF_COLS;
    for (row = 0; row < SENSOR_ROWS; row++)
    {
        row_sum[row] = 0;
        for (col = col_begin; col < col_end; col++)
            row_sum[row] += input_data[row * SENSOR_COLS + col];
        total += row_sum[row];
    }
    if (total == 0) return 100;

    /* 保留最大的3行；相同压力的行也必须分别计入。 */
    for (row = 0; row < SENSOR_ROWS; row++) {
        uint32_t value = row_sum[row];
        if (value >= top[0]) {
            top[2] = top[1]; top[1] = top[0]; top[0] = value;
        } else if (value >= top[1]) {
            top[2] = top[1]; top[1] = value;
        } else if (value > top[2]) {
            top[2] = value;
        }
    }
    uint32_t top3 = top[0] + top[1] + top[2];
    uint32_t frac = top3 * 100u / total;
    return (uint8_t)(frac > 100u ? 100u : frac);
}

static void extract_local_half_matrix(const uint8_t *input_data, uint8_t is_left_bed,
                                      uint8_t local_matrix[SENSOR_HALF_SIZE])
{
    int row, col;
    if (is_left_bed) {
        for (row = 0; row < SENSOR_ROWS; row++) {
            for (col = 0; col < SENSOR_HALF_COLS; col++) {
                local_matrix[row * SENSOR_HALF_COLS + col] =
                    input_data[row * SENSOR_COLS + col];
            }
        }
    } else {
        for (row = 0; row < SENSOR_ROWS; row++) {
            for (col = 0; col < SENSOR_HALF_COLS; col++) {
                /* 将右半侧镜像到与左半侧相同的局部方向：列0=床外侧边缘，列15=床中央 (2026-03-30) */
                local_matrix[row * SENSOR_HALF_COLS + col] =
                    input_data[row * SENSOR_COLS + (SENSOR_COLS - 1 - col)];
            }
        }
    }
}

static uint32_t sum_local_rect(const uint8_t local_matrix[SENSOR_HALF_SIZE],
                               int row_start, int row_end,
                               int col_start, int col_end)
{
    uint32_t sum = 0;
    int row, col;
    for (row = row_start; row < row_end; row++) {
        for (col = col_start; col < col_end; col++) {
            sum += local_matrix[row * SENSOR_HALF_COLS + col];
        }
    }
    return sum;
}

static uint8_t detect_leg_status_from_posture(const uint8_t *input_data,
                                              uint8_t is_left_bed,
                                              uint8_t posture)
{
    uint8_t local_matrix[SENSOR_HALF_SIZE];

    if (!input_data || posture == 0xFF || posture == 0) {
        return 0xFF;
    }

    extract_local_half_matrix(input_data, is_left_bed, local_matrix);

    if (posture == 1) {
        int32_t f_supine = (int32_t)sum_local_rect(local_matrix, 10, 22, 4, 8) -
                           (int32_t)sum_local_rect(local_matrix, 10, 22, 9, 14);
        return (f_supine <= 2718) ? 1 : 0;
    }

    if (posture == 2) {
        uint32_t f_left_side = sum_local_rect(local_matrix, 20, 22, 0, 16);
        return (f_left_side >= 1143U) ? 1 : 0;
    }

    if (posture == 3) {
        uint32_t f_right_side = sum_local_rect(local_matrix, 8, 13, 12, 14);
        return (f_right_side >= 159U) ? 1 : 0;
    }

    return 0xFF;
}

/* ========== 臀部区域检测 ========== (2026-03-25) */

/**
 * @brief 检测臀部占用的气囊区域
 *
 * 算法：
 *   1. 计算4个气囊区域（行5-17，每区域4列×13行=52点）的压力和
 *   2. 找到压力最大的区域
 *   3. 若相邻区域压力 >= 最大值70%（即70%范围内），也标记为占用
 *
 * 左半床气囊列范围（0-indexed）：
 *   AB1=列12-15(内侧/床中央), AB2=列8-11, AB3=列4-7, AB4=列0-3(外侧/床边缘)
 * 右半床气囊列范围（0-indexed）：
 *   AB1=列16-19(内侧/床中央), AB2=列20-23, AB3=列24-27, AB4=列28-31(外侧/床边缘)
 *
 * @param input_data  704字节传感器数据（22×32矩阵）
 * @param butt_regions 输出：占用的气囊编号数组（1-4），最多4个
 * @param butt_count   输出：占用的气囊数量
 * @param is_left_bed  1=左半床，0=右半床
 * (2026-03-25)
 */
void Detect_Butt_Regions(const uint8_t *input_data, uint8_t *butt_regions,
                          uint8_t *butt_count, uint8_t is_left_bed)
{
    /* 左右半床各气囊起始列（AB1-AB4，0-indexed） (2026-03-25) */
    static const int AB_COL_LEFT[4]  = {12, 8, 4, 0};   /* 内侧→外侧 */
    static const int AB_COL_RIGHT[4] = {16, 20, 24, 28}; /* 内侧→外侧 */

    uint32_t ab_sum[4] = {0, 0, 0, 0};
    uint32_t max_sum   = 0;
    int      max_idx   = 0;
    uint8_t  occupied[4] = {0, 0, 0, 0};
    int i, row, col;

    const int *col_starts = is_left_bed ? AB_COL_LEFT : AB_COL_RIGHT;

    /* 步骤1：计算每个气囊区域压力和（行5-17，共13行） (2026-03-25) */
    for (i = 0; i < 4; i++) {
        int cs = col_starts[i];
        for (row = 5; row <= 17; row++) {
            for (col = cs; col < cs + 4; col++) {
                ab_sum[i] += input_data[row * SENSOR_COLS + col];
            }
        }
        if (ab_sum[i] > max_sum) {
            max_sum = ab_sum[i];
            max_idx = i;
        }
    }

    *butt_count = 0;
    if (max_sum == 0) {
        return;
    }

    /* 步骤2：标记最大值区�?(2026-03-25) */
    occupied[max_idx] = 1;

    /* 步骤3：相邻区域若在最大�?0%范围内（>=90%），也标记为占用 (2026-03-25) */
    uint32_t threshold = max_sum * 7 / 10;
    if (max_idx > 0 && ab_sum[max_idx - 1] >= threshold) {
        occupied[max_idx - 1] = 1;
    }
    if (max_idx < 3 && ab_sum[max_idx + 1] >= threshold) {
        occupied[max_idx + 1] = 1;
    }

    /* 步骤4：填充输出数组（气囊编号1-4�?(2026-03-25) */
    for (i = 0; i < 4; i++) {
        if (occupied[i]) {
            butt_regions[(*butt_count)++] = (uint8_t)(i + 1);
        }
    }

    //POST_LOG("BUTT %s: AB1=%u AB2=%u AB3=%u AB4=%u max=AB%d count=%d",
      //       is_left_bed ? "L" : "R",
       //      (unsigned)ab_sum[0], (unsigned)ab_sum[1],
       //      (unsigned)ab_sum[2], (unsigned)ab_sum[3],
       //      max_idx + 1, *butt_count);
}

/* ========== 睡姿EMA平滑辅助函数 ========== (2026-03-25) */

/**
 * @brief 重置单个人员槽的EMA状态（人员离开或到达时调用）
 * (2026-03-25)
 */
static uint8_t has_region(const uint8_t *regions, uint8_t count, uint8_t region)
{
    uint8_t i;

    if (!regions) {
        return 0;
    }

    for (i = 0; i < count && i < 4; i++) {
        if (regions[i] == region) {
            return 1;
        }
    }

    return 0;
}

static uint8_t is_exact_region_set(const uint8_t *regions, uint8_t count,
                                   const uint8_t *expected, uint8_t expected_count)
{
    uint8_t i;

    if (count != expected_count) {
        return 0;
    }

    for (i = 0; i < count; i++) {
        if (regions[i] != expected[i]) {
            return 0;
        }
    }

    return 1;
}

static void set_single_region(uint8_t *regions, uint8_t *count, uint8_t region)
{
    if (!regions || !count || region < 1 || region > 4) {
        return;
    }

    regions[0] = region;
    *count = 1;
}

/* 根据睡姿、腿部状态和臀部位置，推断膝盖气囊充气区域 (2026-03-25) */
static void Infer_Knee_Regions(uint8_t posture, uint8_t leg_status,
                               const uint8_t *butt_regions, uint8_t butt_count,
                               uint8_t *knee_regions, uint8_t *knee_count)
{
    static const uint8_t butt_23[2] = {2, 3};

    if (!knee_regions || !knee_count) {
        return;
    }

    rt_memset(knee_regions, 0, 4);
    *knee_count = 0;

    if (!butt_regions || butt_count == 0 || posture == 0xFF || posture == 0) {
        return;
    }

    if (posture == 1) {
        return;
    }

    if (is_exact_region_set(butt_regions, butt_count, butt_23, 2)) {
        return;
    }

    if (posture == 2) {
        if (leg_status == 1 && has_region(butt_regions, butt_count, 2)) {
            set_single_region(knee_regions, knee_count, 4);
        }
        return;
    }

    if (posture == 3) {
        if (leg_status == 1 &&
            (has_region(butt_regions, butt_count, 3) || has_region(butt_regions, butt_count, 4))) {
            set_single_region(knee_regions, knee_count, 1);
        }
    }
}

static void reset_posture_ema(float *ema, uint8_t *pending, uint8_t *stable_cnt)
{
    ema[0] = ema[1] = ema[2] = 0.0f;
    *pending    = 0xFF;
    *stable_cnt = 0;
}

/**
 * @brief 用新推理概率更新EMA，返回经迟滞确认后的姿势�?
 *
 * 流程�?
 *   1. EMA更新：ema[i] = alpha * prob[i] + (1-alpha) * ema[i]
 *   2. argmax(ema) 得到候选姿�?
 *   3. 若候选与上次相同则稳定计�?1，否则重置为1
 *   4. 稳定计数达到阈值才提交新姿势，否则保持当前�?
 *
 * @param probs         推理输出概率数组 [3]
 * @param ema           EMA状态数�?[3]（持久化，跨帧）
 * @param pending       待确认姿势argmax（持久化�?
 * @param stable_cnt    稳定帧计数（持久化）
 * @param cur_posture   当前已提交姿势（未达阈值时原样返回�?
 * @return 更新后的姿势值（1=仰卧, 2=左侧, 3=右侧�?
 * (2026-03-25)
 */
static uint8_t update_posture_ema(const float *probs, float *ema,
                                   uint8_t *pending, uint8_t *stable_cnt,
                                   uint8_t cur_posture)
{
    int i;
    uint8_t argmax = 0;

    /* 步骤1：更新EMA (2026-03-25) */
    for (i = 0; i < 3; i++) {
        ema[i] = POSTURE_EMA_ALPHA * probs[i] + (1.0f - POSTURE_EMA_ALPHA) * ema[i];
    }

    /* 步骤2：求argmax (2026-03-25) */
    for (i = 1; i < 3; i++) {
        if (ema[i] > ema[argmax]) argmax = (uint8_t)i;
    }

    /* 步骤3：迟滞稳定计�?(2026-03-25) */
    if (argmax == *pending) {
        if (*stable_cnt < 0xFF) (*stable_cnt)++;
    } else {
        *pending    = argmax;
        *stable_cnt = 1;
    }

    /* 步骤4：达到稳定阈值才提交 (2026-03-25) */
    if (*stable_cnt >= POSTURE_STABLE_THRESHOLD) {
     //   POST_LOG("EMA committed class=%d ema=[%d%% %d%% %d%%]",
     //            (int)argmax,
     //            (int)(ema[0]*100), (int)(ema[1]*100), (int)(ema[2]*100));
        return (uint8_t)(argmax + 1);  /* 转为1-based: 1=仰卧,2=左侧,3=右侧 */
    }

    return cur_posture;  /* 未达阈值，保持当前姿势 */
}

/* ========== Model处理函数 ========== (2026-02-24) */

/**
 * @brief Model处理函数 - 使用矩特征(7维)+SVM-RBF进行睡姿检测 (2026-07-21)
 * @param input 输入704字节传感器数据(22x32矩阵)
 * @return 人数 (0=空床, 1=一人, 2=两人)
 */
int Model(const uint8_t *input)
{
    s_person_count = 0;
    /* s_posture_0/1 不在此重置，由EMA逻辑管理（人员离开时重置） (2026-03-25) */
    s_leg_status_0 = 0xFF;
    s_leg_status_1 = 0xFF;
    g_posture_uncertain_0 = 0;
    g_posture_uncertain_1 = 0;

    if (!input)
    {
        return 0;
    }

    /* 运动判断：计算相邻帧704点的平均绝对变化。
     * 翻身时压力中心移动，即使总压力相近，分布变化仍会明显增大。 */
    if (s_motion_prev_valid) {
        uint32_t diff_sum = 0;
        uint16_t changed_count = 0;
        uint16_t mi;
        for (mi = 0; mi < 704u; mi++) {
            uint8_t a = input[mi];
            uint8_t b = s_motion_prev_frame[mi];
            uint8_t d = (a > b) ? (uint8_t)(a - b) : (uint8_t)(b - a);
            diff_sum += d;
            if (d >= 2u)
                changed_count++;
        }
        uint32_t diff_avg = diff_sum / 704u;
        {
            uint8_t motion_detected =
                (diff_avg >= MOTION_DIFF_AVG_ENTER && changed_count >= MOTION_CHANGED_MIN) ? 1u : 0u;
            uint8_t motion_stable =
                (diff_avg < MOTION_DIFF_AVG_EXIT || changed_count < MOTION_CHANGED_EXIT) ? 1u : 0u;

            if (!g_posture_in_motion) {
                s_motion_stable_count = 0u;
                if (motion_detected) {
                    if (s_motion_enter_count < MOTION_ENTER_FRAMES)
                        s_motion_enter_count++;
                    if (s_motion_enter_count >= MOTION_ENTER_FRAMES) {
                        g_posture_in_motion = 1u;
                        s_motion_enter_count = 0u;
                        POST_LOG("MOTION start diff_avg=%lu changed=%u",
                                 (unsigned long)diff_avg, (unsigned)changed_count);
                    }
                } else {
                    s_motion_enter_count = 0u;
                }
            } else {
                s_motion_enter_count = 0u;
                if (motion_stable) {
                    if (s_motion_stable_count < MOTION_STABLE_FRAMES)
                        s_motion_stable_count++;
                    if (s_motion_stable_count >= MOTION_STABLE_FRAMES) {
                        g_posture_in_motion = 0u;
                        s_motion_stable_count = 0u;
                        POST_LOG("MOTION stop diff_avg=%lu changed=%u",
                                 (unsigned long)diff_avg, (unsigned)changed_count);
                    }
                } else {
                    s_motion_stable_count = 0u;
                }
            }
        }
    } else {
        g_posture_in_motion = 0u;
        s_motion_prev_valid = 1u;
    }
    rt_memcpy(s_motion_prev_frame, input, sizeof(s_motion_prev_frame));


    /* 自适应基线校准 + 行级特征检测 (2026-09-04) */
    uint32_t left_pressure  = calc_sum_left_half(input);
    uint32_t right_pressure = calc_sum_right_half(input);

    /* 归一化平均压力，整数除法，SENSOR_HALF_SIZE=352 (2026-03-14) */
    uint16_t left_avg  = (uint16_t)(left_pressure  / SENSOR_HALF_SIZE);
    uint16_t right_avg = (uint16_t)(right_pressure / SENSOR_HALF_SIZE);
    /* 左右半床分别计算形状特征，防止一侧真人掩盖另一侧手压。 */
    uint8_t left_max_consec  = calc_half_max_consec_rows(input, 1u);
    uint8_t right_max_consec = calc_half_max_consec_rows(input, 0u);
    uint8_t left_top3_frac   = calc_half_top3_row_frac_x100(input, 1u);
    uint8_t right_top3_frac  = calc_half_top3_row_frac_x100(input, 0u);

#if 0 /* 暂停启动校准采集；恢复时与上方校准状态变量一同启用。 */
    uint16_t left_col_max  = calc_max_column_left(input);
    uint16_t right_col_max = calc_max_column_right(input);

    /* 启动校准阶段：采集空床基线，期间不做检测 (2026-03-14) */
    if (!s_calib_done) {
        /* 上电保护：若第一帧压力已超过明显有人阈值，跳过校准直接使用默认阈值 (2026-07-27) */
        if (s_calib_count == 0u) {
            uint32_t boot_total = calc_704_sum(input);
            if (boot_total > 5000u) {
                s_threshold_left  = PERSON_DETECT_MARGIN;
                s_threshold_right = PERSON_DETECT_MARGIN;
                s_calib_done = 1u;
                SEGGER_RTT_printf(0, "[CALIB] skipped: person at boot, total=%u thr=%d\r\n",
                                  (unsigned)boot_total, PERSON_DETECT_MARGIN);
                return 0;
            }
        }
        s_calib_sum_left  += left_avg;
        s_calib_sum_right += right_avg;
        s_calib_col_left  += left_col_max;
        s_calib_col_right += right_col_max;
        s_calib_count++;
        /* 每帧打印校准进度 (2026-08-26) */
        //SEGGER_RTT_printf(0, "[CALIB] frame=%d/%d L_avg=%u R_avg=%u\r\n",
          //                (int)s_calib_count, PERSON_CALIB_FRAMES,
           //               (unsigned)left_avg, (unsigned)right_avg);
        if (s_calib_count >= PERSON_CALIB_FRAMES) {
            s_threshold_left  = (uint16_t)(s_calib_sum_left  / PERSON_CALIB_FRAMES) + PERSON_DETECT_MARGIN;
            s_threshold_right = (uint16_t)(s_calib_sum_right / PERSON_CALIB_FRAMES) + PERSON_DETECT_MARGIN;
            s_calib_done = 1;
            SEGGER_RTT_printf(0, "[CALIB] done. thr_left:%d thr_right:%d\r\n", s_threshold_left, s_threshold_right);
        }
        return 0;
    }
#endif

    /* 每帧打印关键检测数值，便于确认“有人”判定卡在哪个条件。 */
  //  SEGGER_RTT_printf(0,
   //   "[DETECT] total=%lu L_avg=%u/%u R_avg=%u/%u consec=%u/%u top3=%u/%u\r\n",
    //  (unsigned long)(left_pressure + right_pressure),
    //  (unsigned)left_avg, (unsigned)s_threshold_left,
    //  (unsigned)right_avg, (unsigned)s_threshold_right,
    //  (unsigned)max_consec, PERSON_CONSEC_ROWS_MIN,
    //  (unsigned)top3_frac_x100, PERSON_TOP3_FRAC_MAX);

    /* 单帧检测：平均压力过阈值后，还必须同时满足人体的长条、分散形状。
     * 手压虽然局部压力大，但连续行少且 top3 占比高，因此不投票。 */
    uint8_t left_top3_limit = (left_max_consec >= PERSON_LONG_ROWS_MIN) ?
        PERSON_THIN_TOP3_FRAC_MAX : PERSON_TOP3_FRAC_MAX;
    uint8_t right_top3_limit = (right_max_consec >= PERSON_LONG_ROWS_MIN) ?
        PERSON_THIN_TOP3_FRAC_MAX : PERSON_TOP3_FRAC_MAX;
    uint8_t left_vote_this =
        (left_avg > s_threshold_left &&
         left_max_consec >= PERSON_CONSEC_ROWS_MIN &&
         left_top3_frac <= left_top3_limit) ? 1u : 0u;
    uint8_t right_vote_this =
        (right_avg > s_threshold_right &&
         right_max_consec >= PERSON_CONSEC_ROWS_MIN &&
         right_top3_frac <= right_top3_limit) ? 1u : 0u;
    uint8_t frame_has_person = (left_vote_this || right_vote_this) ? 1u : 0u;

    s_vote_buf_left[s_vote_index]  = left_vote_this;
    s_vote_buf_right[s_vote_index] = right_vote_this;
    s_vote_index = (s_vote_index + 1) % PERSON_VOTE_WINDOW;

    /* 统计投票，4/5多数决判定 (2026-03-14) */
    uint8_t left_votes = 0, right_votes = 0;
    uint8_t vi;
    for (vi = 0; vi < PERSON_VOTE_WINDOW; vi++) {
        left_votes  += s_vote_buf_left[vi];
        right_votes += s_vote_buf_right[vi];
    }
    //SEGGER_RTT_printf(0,
     //   "[VOTE] left_votes=%d/%d right_votes=%d/%d -> L_person=%d R_person=%d\r\n",
     //   (int)left_votes, PERSON_VOTE_THRESHOLD,
     //   (int)right_votes, PERSON_VOTE_THRESHOLD,
     //   (int)(left_votes >= PERSON_VOTE_THRESHOLD),
     //   (int)(right_votes >= PERSON_VOTE_THRESHOLD));

    /* 占用迟滞：上床用4/5投票快速确认；已有人时，只有连续多帧本侧完全
     * 没有压力票才确认离床。翻身、瞬时掉点不会立刻清姿势或更新气囊。 */
    if (!s_left_has_person) {
        s_leave_count_left = 0u;
        if (left_votes >= PERSON_VOTE_THRESHOLD)
            s_left_has_person = 1u;
    } else if (left_vote_this) {
        s_leave_count_left = 0u;
    } else {
        uint8_t left_shape_invalid =
            (left_avg > s_threshold_left &&
             (left_max_consec < PERSON_CONSEC_ROWS_MIN ||
              left_top3_frac > left_top3_limit)) ? 1u : 0u;
        uint8_t leave_limit = left_shape_invalid ?
            PERSON_INVALID_SHAPE_LEAVE_FRAMES : PERSON_LEAVE_FRAMES;
        if (s_leave_count_left < leave_limit)
            s_leave_count_left++;
        if (s_leave_count_left >= leave_limit) {
            s_left_has_person = 0u;
            s_leave_count_left = 0u;
            POST_LOG("PERSON left leave confirmed after %u frames%s",
                     (unsigned)leave_limit, left_shape_invalid ? " (invalid shape)" : "");
        }
    }

    if (!s_right_has_person) {
        s_leave_count_right = 0u;
        if (right_votes >= PERSON_VOTE_THRESHOLD)
            s_right_has_person = 1u;
    } else if (right_vote_this) {
        s_leave_count_right = 0u;
    } else {
        uint8_t right_shape_invalid =
            (right_avg > s_threshold_right &&
             (right_max_consec < PERSON_CONSEC_ROWS_MIN ||
              right_top3_frac > right_top3_limit)) ? 1u : 0u;
        uint8_t leave_limit = right_shape_invalid ?
            PERSON_INVALID_SHAPE_LEAVE_FRAMES : PERSON_LEAVE_FRAMES;
        if (s_leave_count_right < leave_limit)
            s_leave_count_right++;
        if (s_leave_count_right >= leave_limit) {
            s_right_has_person = 0u;
            s_leave_count_right = 0u;
            POST_LOG("PERSON right leave confirmed after %u frames%s",
                     (unsigned)leave_limit, right_shape_invalid ? " (invalid shape)" : "");
        }
    }

    int left_has_person  = (int)s_left_has_person;
    int right_has_person = (int)s_right_has_person;

   // SEGGER_RTT_printf(0,
   //   "[PERSON] frame=%u L(avg=%u/%u rows=%u top3=%u/%u vote=%u) R(avg=%u/%u rows=%u top3=%u/%u vote=%u) votes=%u/%u leave=%u/%u person=%d/%d count=%d\r\n",
   //   (unsigned)frame_has_person,
   //   (unsigned)left_avg, (unsigned)s_threshold_left,
   //   (unsigned)left_max_consec, (unsigned)left_top3_frac, (unsigned)left_top3_limit,
   //   (unsigned)left_vote_this,
   //   (unsigned)right_avg, (unsigned)s_threshold_right,
   //   (unsigned)right_max_consec, (unsigned)right_top3_frac, (unsigned)right_top3_limit,
   //   (unsigned)right_vote_this,
   //   (unsigned)left_votes, (unsigned)right_votes,
   //   (unsigned)s_leave_count_left, (unsigned)s_leave_count_right,
   //   left_has_person, right_has_person,
   //   left_has_person + right_has_person);

    /* 人员状态变化时重置EMA，防止旧数据污染新状�?(2026-03-25) */
    if ((uint8_t)left_has_person != s_prev_left_person) {
        reset_posture_ema(s_posture_ema_0, &s_posture_pending_0, &s_posture_stable_cnt_0);
        if (!left_has_person) s_posture_0 = 0xFF;  /* 人离开，清除姿�?*/
    }
    if ((uint8_t)right_has_person != s_prev_right_person) {
        reset_posture_ema(s_posture_ema_1, &s_posture_pending_1, &s_posture_stable_cnt_1);
        if (!right_has_person) s_posture_1 = 0xFF;  /* 人离开，清除姿�?*/
    }
    s_prev_left_person  = (uint8_t)left_has_person;
    s_prev_right_person = (uint8_t)right_has_person;

    if (!left_has_person && !right_has_person) {
        POST_LOG("PERSON none: L_avg=%u/%u R_avg=%u/%u",
                 (unsigned)left_avg, (unsigned)s_threshold_left,
                 (unsigned)right_avg, (unsigned)s_threshold_right);
        return 0;
    }

    s_person_count = (uint8_t)(left_has_person + right_has_person);
    if (g_posture_in_motion) {
        /* 翻身过渡帧不参与EMA，保持上一次已确认姿势。 */
        s_posture_pending_0 = 0xFF;
        s_posture_pending_1 = 0xFF;
        s_posture_stable_cnt_0 = 0;
        s_posture_stable_cnt_1 = 0;
        POST_LOG("POSTURE paused: in motion, keep p0=%d p1=%d",
                 (int)s_posture_0, (int)s_posture_1);
        return s_person_count;
    }

    if (left_has_person && right_has_person)
    {
        s_person_count = 2;

        /* 双人姿势推理：各自补零后传入分类器，分类器内部清零对侧再自动选取半区，
         * 与原来补零的逻辑完全等价。左侧人is_right_person=0，右侧人is_right_person=1。
         * (2026-08-27) */
        float left_proba[3] = {0.0f, 0.0f, 0.0f};
        float left_svm_conf = 0.0f;
        uint8_t left_conflict = 0;
        int8_t left_label = Posture_Classify(input, 0, left_proba, &left_svm_conf, &left_conflict);
            POST_LOG("POSTURE stage=lr_node side=L selected=%d svm_conf=%d conflict=%u",
                 (int)left_label, (int)(left_svm_conf * 100.0f), (unsigned)left_conflict);
        if (left_label >= 0 && !left_conflict)
        {
            g_posture_uncertain_0 = 0;
            s_posture_0 = update_posture_ema(left_proba, s_posture_ema_0,
                                             &s_posture_pending_0, &s_posture_stable_cnt_0,
                                             s_posture_0);
            POST_LOG("SVM posture_0=%d", s_posture_0);
        }
        else {
            /* 无接触或双模型冲突：保持已确认姿势，但打断连续稳定确认。 */
            g_posture_uncertain_0 = (left_label >= 0) ? 1u : 0u;
            s_posture_pending_0 = 0xFF;
            s_posture_stable_cnt_0 = 0;
        }

        float right_proba[3] = {0.0f, 0.0f, 0.0f};
        float right_svm_conf = 0.0f;
        uint8_t right_conflict = 0;
        int8_t right_label = Posture_Classify(input, 1, right_proba, &right_svm_conf, &right_conflict);
            POST_LOG("POSTURE stage=lr_node side=R selected=%d svm_conf=%d conflict=%u",
                 (int)right_label, (int)(right_svm_conf * 100.0f), (unsigned)right_conflict);
        if (right_label >= 0 && !right_conflict)
        {
            g_posture_uncertain_1 = 0;
            s_posture_1 = update_posture_ema(right_proba, s_posture_ema_1,
                                             &s_posture_pending_1, &s_posture_stable_cnt_1,
                                             s_posture_1);
            POST_LOG("SVM posture_1=%d", s_posture_1);
        }
        else {
            g_posture_uncertain_1 = (right_label >= 0) ? 1u : 0u;
            s_posture_pending_1 = 0xFF;
            s_posture_stable_cnt_1 = 0;
        }
    }
    else if (left_has_person || right_has_person)
    {
        s_person_count = 1;

        /* 单人姿势推理：传入完整22x32矩阵，分类器内部清零对侧后推理。
         * 左侧人is_right_person=0，右侧人is_right_person=1。(2026-08-27) */
        float posture_proba[3] = {0.0f, 0.0f, 0.0f};
        float posture_svm_conf = 0.0f;
        uint8_t posture_conflict = 0;
        int8_t posture_label = Posture_Classify(input, right_has_person ? 1 : 0,
                                                     posture_proba, &posture_svm_conf,
                                                     &posture_conflict);
            POST_LOG("POSTURE stage=lr_node_single side=%s selected=%d svm_conf=%d conflict=%u",
                 left_has_person ? "L" : "R", (int)posture_label,
                 (int)(posture_svm_conf * 100.0f), (unsigned)posture_conflict);
        if (posture_label >= 0 && !posture_conflict)
        {
            if (left_has_person) {
                g_posture_uncertain_0 = 0;
                s_posture_0 = update_posture_ema(posture_proba, s_posture_ema_0,
                                                 &s_posture_pending_0, &s_posture_stable_cnt_0,
                                                 s_posture_0);
                POST_LOG("SVM posture_0=%d", s_posture_0);
            } else {
                g_posture_uncertain_1 = 0;
                s_posture_1 = update_posture_ema(posture_proba, s_posture_ema_1,
                                                 &s_posture_pending_1, &s_posture_stable_cnt_1,
                                                 s_posture_1);
                POST_LOG("SVM posture_1=%d", s_posture_1);
            }
        }
        else if (left_has_person) {
            g_posture_uncertain_0 = (posture_label >= 0) ? 1u : 0u;
            s_posture_pending_0 = 0xFF;
            s_posture_stable_cnt_0 = 0;
        } else {
            g_posture_uncertain_1 = (posture_label >= 0) ? 1u : 0u;
            s_posture_pending_1 = 0xFF;
            s_posture_stable_cnt_1 = 0;
        }
    }


    if (left_has_person) {
        s_leg_status_0 = detect_leg_status_from_posture(input, 1, s_posture_0);
        POST_LOG("LEG left posture=%d leg=%d", s_posture_0, s_leg_status_0);
    }
    if (right_has_person) {
        s_leg_status_1 = detect_leg_status_from_posture(input, 0, s_posture_1);
        POST_LOG("LEG right posture=%d leg=%d", s_posture_1, s_leg_status_1);
    }

    /* 臀部位置检测（有人的半侧才检测） (2026-03-25) */
    rt_memset(s_butt_regions_0, 0, sizeof(s_butt_regions_0));
    rt_memset(s_butt_regions_1, 0, sizeof(s_butt_regions_1));
    s_butt_count_0 = 0;
    s_butt_count_1 = 0;
    rt_memset(s_knee_regions_0, 0, sizeof(s_knee_regions_0));
    rt_memset(s_knee_regions_1, 0, sizeof(s_knee_regions_1));
    s_knee_count_0 = 0;
    s_knee_count_1 = 0;
    if (left_has_person) {
        Detect_Butt_Regions(input, s_butt_regions_0, &s_butt_count_0, 1);
        Infer_Knee_Regions(s_posture_0, s_leg_status_0,
                           s_butt_regions_0, s_butt_count_0,
                           s_knee_regions_0, &s_knee_count_0);
    }
    if (right_has_person) {
        Detect_Butt_Regions(input, s_butt_regions_1, &s_butt_count_1, 0);
        Infer_Knee_Regions(s_posture_1, s_leg_status_1,
                           s_butt_regions_1, s_butt_count_1,
                           s_knee_regions_1, &s_knee_count_1);
    }

    return s_person_count;
}

/* ========== 线程相关 ========== (2026-02-24) */

/* 线程入口函数 (2026-02-24) */
static void ai_thread_entry(void *parameter)
{
    (void)parameter;
    rt_uint32_t e;

    /* 上次成功触发气囊命令时的姿势快照，用于判断是否真正发生变化 (2026-08-27) */
    static uint8_t s_last_airbag_posture_0 = 0xFF;
    static uint8_t s_last_airbag_posture_1 = 0xFF;
    static uint8_t s_last_airbag_person    = 0xFF;

    /* 不再依赖CNN模型初始化(AI_Init)：单人/双人姿势推理使用矩特征+LR/SVM双模型，
     * 无需等待CNN网络就绪即可直接进入主循环 (2026-07-21) */
    while (1)
    {
        if (rt_event_recv(&data_ready_event, 0x01, RT_EVENT_FLAG_OR | RT_EVENT_FLAG_CLEAR, RT_WAITING_FOREVER, &e) == RT_EOK)
        {
            (void)Model(Origin_MattressData);

            rt_enter_critical();

            /* 姿势稳定确认逻辑（2026-08-27）：
             * 先用旧的 g_posture_* 做比较，确认变化后才更新全局值，
             * 避免同帧赋值导致比较条件永远为假 */
            /* 与上次已触发气囊命令时的姿势快照比较，而不是与实时的 g_posture_* 比较
             * 避免 g_posture_* 被提前更新导致 changed 永远为0 (2026-08-27) */
            uint8_t posture_actually_changed =
                (s_posture_0 != s_last_airbag_posture_0 ||
                 s_posture_1 != s_last_airbag_posture_1 ||
                 s_person_count != s_last_airbag_person);
            /* 人员检测已完成；这里只检查“当前有人侧是否已有确认姿势”。
             * 姿势本身已通过双模型一致、EMA和连续5帧确认，不再重复等待气囊稳定帧。 */
            uint8_t all_present_sides_posture_valid =
                (!s_left_has_person  || (s_posture_0 != 0xFF && !g_posture_uncertain_0)) &&
                (!s_right_has_person || (s_posture_1 != 0xFF && !g_posture_uncertain_1));

            if (posture_actually_changed && all_present_sides_posture_valid)
            {
                g_posture_changed = 1;
                s_last_airbag_posture_0 = s_posture_0;
                s_last_airbag_posture_1 = s_posture_1;
                s_last_airbag_person    = s_person_count;
                POST_LOG("AIRBAG confirmed: p0=%d p1=%d cnt=%d",
                         (int)s_posture_0, (int)s_posture_1, (int)s_person_count);
            }

            g_person_count = s_person_count;
            g_posture_0    = s_posture_0;
            g_posture_1    = s_posture_1;
            g_leg_status_0 = s_leg_status_0;
            g_leg_status_1 = s_leg_status_1;
            rt_memcpy(g_butt_regions_0, s_butt_regions_0, 4);
            rt_memcpy(g_butt_regions_1, s_butt_regions_1, 4);
            g_butt_count_0 = s_butt_count_0;
            g_butt_count_1 = s_butt_count_1;
            rt_memcpy(g_knee_regions_0, s_knee_regions_0, 4);
            rt_memcpy(g_knee_regions_1, s_knee_regions_1, 4);
            g_knee_count_0 = s_knee_count_0;
            g_knee_count_1 = s_knee_count_1;
            rt_exit_critical();
        }
    }
}

/* AI线程初始化，使用静态栈，不占用堆内存 (2026-07-27) */
int ai_thread_init(void)
{
    rt_err_t result = rt_thread_init(&ai_thread,
                                     "ai_task",
                                     ai_thread_entry,
                                     RT_NULL,
                                     &ai_thread_stack[0],
                                     AI_THREAD_STACK_SIZE,
                                     20,
                                     10);
    if (result != RT_EOK)
    {
        SEGGER_RTT_WriteString(0, "[ai_thread_init] failed to create ai_task\r\n");
        return -RT_ERROR;
    }

    result = rt_thread_startup(&ai_thread);
    if (result != RT_EOK)
    {
        SEGGER_RTT_WriteString(0, "[ai_thread_init] failed to start ai_task\r\n");
        return result;
    }
    return 0;
}
INIT_APP_EXPORT(ai_thread_init);

/* ========== BMI和气囊控制函数 ========== (2026-02-25) */

/**
 * @brief 计算BMI并返回类别 (2026-02-25)
 */
BMI_Category Get_BMI_Category(uint8_t weight_kg, uint8_t height_cm)
{
    if (height_cm == 0 || weight_kg == 0) {
        return BMI_NORMAL;
    }

    float height_m = (float)height_cm / 100.0f;
    float bmi = (float)weight_kg / (height_m * height_m);

    if (bmi < 18.5f)       return BMI_UNDERWEIGHT;
    else if (bmi < 25.0f)  return BMI_NORMAL;
    else if (bmi < 30.0f)  return BMI_OVERWEIGHT;
    else if (bmi < 35.0f)  return BMI_OBESE;
    else                   return BMI_SEVERELY_OBESE;
}

/* 气囊压力查找表 (2026-02-25) */
/* 格式: [BMI类别][姿势][气囊区域] */
/* 姿势: 0=仰卧, 1/2=侧卧 */
/* 气囊区域: 0=肩部, 1=腰部, 2=臀部, 3=小腿 */
static const uint8_t AIRBAG_LOOKUP_TABLE[5][2][4] = {
    /* BMI_UNDERWEIGHT (BMI < 18.5)：罗敏 */
    {
        {35, 77, 64, 13},  /* 仰卧 */
        {71, 59, 61, 12}   /* 侧卧 */
    },
    /* BMI_NORMAL (BMI 18.5-24.9)：胡浩宇 */
    {
        {77, 82, 86, 83},  /* 仰卧 */
        { 7, 84, 82, 80}   /* 侧卧 */
    },
    /* BMI_OVERWEIGHT (BMI 25.0-29.9)：桂经理（桂环林） */
    {
        {12, 87, 29, 81},  /* 仰卧 */
        {22, 89, 32, 80}   /* 侧卧 */
    },
    /* BMI_OBESE (BMI 30.0-34.9)：辉哥 */
    {
        {50, 53, 46, 44},  /* 仰卧 */
        {22, 23, 47, 20}   /* 侧卧 */
    },
    /* BMI_SEVERELY_OBESE (BMI >= 35.0)：崔少雯 */
    {
        {74, 63, 64, 89},  /* 仰卧 */
        {49, 67, 61, 44}   /* 侧卧 */
    }
};

/**
 * @brief 根据性别、身高和睡姿获取头部气囊目标值
 *
 * 性别协议值：0=男，1=女。返回0xFF表示性别、身高或睡姿无效，
 * 调用方应保留原有的保守默认值。
 * 目标值直接取对应身高档代表样本的 apr_pct[00]，不叠加软硬度偏移。
 */
uint8_t Get_Head_Airbag_Target(uint8_t gender, uint8_t height_cm, uint8_t posture)
{
    uint8_t posture_idx;

    if (height_cm == 0 || (gender != 0 && gender != 1)) {
        return 0xFF;
    }
    if (posture == 1) {
        posture_idx = 0; /* 仰卧 */
    } else if (posture == 2 || posture == 3) {
        posture_idx = 1; /* 侧卧 */
    } else {
        return 0xFF;
    }

    if (gender == 0) {
        /* 男：<=164cm 桂环林，165~174cm 辉哥，>=175cm 啊鹏 */
        static const uint8_t male_head[3][2] = {
            {11, 26}, {50, 78}, {25, 65}
        };
        uint8_t height_idx = (height_cm <= 164) ? 0 : ((height_cm <= 174) ? 1 : 2);
        return male_head[height_idx][posture_idx];
    } else {
        /* 女：<=154cm 崔少雯，155~164cm 罗敏，>=165cm 周周 */
        static const uint8_t female_head[3][2] = {
            {67, 70}, {18, 11}, {19, 45}
        };
        uint8_t height_idx = (height_cm <= 154) ? 0 : ((height_cm <= 164) ? 1 : 2);
        return female_head[height_idx][posture_idx];
    }
}

/**
 * @brief 根据BMI、姿势和软硬度偏好获取气囊压力配置 (2026-02-25)
 */
void Get_Airbag_Profile(BMI_Category bmi_cat, uint8_t posture, uint8_t softness_pref, uint8_t *airbag_output)
{
    int i;
    uint8_t posture_idx;
    int8_t softness_offset;

    if (!airbag_output) {
        return;
    }

    for (i = 0; i < 9; i++) {
        airbag_output[i] = 0xFF;
    }

    if (posture == 0xFF || posture == 0) {
        return;
    }

    if (bmi_cat < BMI_UNDERWEIGHT || bmi_cat > BMI_SEVERELY_OBESE) {
        return;
    }

    posture_idx = (posture == 1) ? 0 : 1;
    softness_offset = ((int8_t)softness_pref - 50) / 2;

    /* 用有符号中间变量计算，防止 softness_offset 为负时 uint8 绕回到高值 (2026-07-27) */
    {
        int16_t v_shoulder = (int16_t)AIRBAG_LOOKUP_TABLE[bmi_cat][posture_idx][0] + softness_offset;
        int16_t v_waist    = (int16_t)AIRBAG_LOOKUP_TABLE[bmi_cat][posture_idx][1] + softness_offset;
        int16_t v_butt     = (int16_t)AIRBAG_LOOKUP_TABLE[bmi_cat][posture_idx][2] + softness_offset;
        int16_t v_calf     = (int16_t)AIRBAG_LOOKUP_TABLE[bmi_cat][posture_idx][3] + softness_offset;

        if (v_shoulder < 0) v_shoulder = 0; if (v_shoulder > 100) v_shoulder = 100;
        if (v_waist    < 0) v_waist    = 0; if (v_waist    > 100) v_waist    = 100;
        if (v_butt     < 0) v_butt     = 0; if (v_butt     > 100) v_butt     = 100;
        if (v_calf     < 0) v_calf     = 0; if (v_calf     > 100) v_calf     = 100;

        uint8_t shoulder = (uint8_t)v_shoulder;
        uint8_t waist    = (uint8_t)v_waist;
        uint8_t butt     = (uint8_t)v_butt;
        uint8_t calf     = (uint8_t)v_calf;

        /* 第一个气囊仅基于睡姿：仰卧=5，侧卧=90 */
        if (posture == 1)
            airbag_output[0] = 5;
        else if (posture == 2 || posture == 3)
            airbag_output[0] = 90;
        else
            airbag_output[0] = 0xFF;

        airbag_output[1] = shoulder;
        airbag_output[2] = waist;
        airbag_output[3] = butt;
        airbag_output[4] = butt;
        airbag_output[5] = butt;
        airbag_output[6] = butt;
        /* 第3路和第8路均为腰部；第9路为小腿。 */
        airbag_output[7] = waist;
        airbag_output[8] = calf;
    }
}

/**
 * @brief 获取默认气囊压力配置，使用BMI_NORMAL和中性软硬度(50) (2026-03-01)
 */
void Get_Default_Airbag_Profile(uint8_t posture, uint8_t *airbag_output)
{
    Get_Airbag_Profile(BMI_NORMAL, posture, 50, airbag_output);
}

/**
 * @brief 根据臀部位置调整气囊压�?(2026-03-01)
 */
void Adjust_Airbag_By_Butt_Position(uint8_t *airbag_output, const uint8_t *butt_regions, uint8_t butt_count, uint8_t is_left_bed, uint8_t posture)
{
    uint8_t butt_val;
    (void)butt_regions;
    (void)butt_count;
    (void)is_left_bed;
    (void)posture;

    if (!airbag_output) {
        return;
    }

    /* 当前阶段不按臀部检测区域区分，四路统一使用查表及软硬偏好计算后的值。 */
    butt_val = airbag_output[3];
    airbag_output[4] = butt_val;
    airbag_output[5] = butt_val;
    airbag_output[6] = butt_val;
}
