/**
 * posture_svm_rbf_classifier.c
 * 体型无关矩特征(7维) + SVM-RBF 三姿势分类器实现。
 *
 * 推理步骤：
 *   1. 输入 data_704（22x32，由 preprocess_848_to_704 从26x32裁出第4~25行）
 *   2. 按 C 端人员位置取固定半区（22x16）：
 *      左侧人（left person, is_right_person=0）→ 列0~15
 *      右侧人（right person, is_right_person=1）→ 列16~31
 *   3. 计算7维归一化中心矩特征：对该半区(22x16)求质心，再求2~3阶中心矩，
 *      除以总压力的幂次消除体重/接触面积影响，只保留姿势的相对几何形状
 *   4. StandardScaler：scaled[i] = (feat[i] - mean[i]) / scale[i]
 *   5. SVM-RBF (libsvm One-vs-One)：
 *      - 对全部1284个支持向量计算RBF核值 K = exp(-gamma * ||x - sv||^2)
 *      - 3个二分类器投票，顺序(0,1),(0,2),(1,2)，得票最多的类别获胜
 *
 * 内存：
 *   - 参数：posture_dual_params.h（排除data_0827的SVM-RBF + LR）
 *   - RAM：  s_half_frame(22*16*4=1408B) + s_kernel_values(1284*4=5136B) 共约 7.4 KB
 * (2026-08-27)
 */

#include "posture_svm_rbf_classifier.h"
#include "posture_dual_params.h"
#include "posture_lr_params.h"

#include "SEGGER_RTT.h"
/* 睡姿分类器调试日志统一入口（SEGGER RTT Channel 0）。 */
#define POST_LOG(fmt, ...) SEGGER_RTT_printf(0, "[POST] " fmt "\r\n", ##__VA_ARGS__)
#include <math.h>
#include <stddef.h>

#define ROWS        22
#define COLS        32
#define HALF_COLS   16

/* 静态工作缓冲区 (2026-08-27) */
static float s_matrix_704[ROWS][COLS];   /* 补零后的完整22x32矩阵 */
static float s_half_frame[ROWS][HALF_COLS];
static float s_kernel_values[DUAL_SVM_N_TOTAL_SV];

/* Forward declaration because the LR adapter is kept next to the shared
 * feature path while the legacy dual-model implementation follows below. */
int8_t Posture_Dual_Classify(const uint8_t *data_704, uint8_t is_right_person,
                             float lr_probs[3], float *svm_confidence,
                             uint8_t *model_conflict);

/**
 * @brief 将 data_704 写入 s_matrix_704，并将指定人员对侧的16列清零
 *
 * 传感器22x32布局（与 Python 的显示坐标相反是有意的）：
 *   右侧人（is_right_person=1）→ 身体在列16~31，清零列0~15
 *   左侧人（is_right_person=0）→ 身体在列0~15，清零列16~31
 *
 * 清零后交给 select_body_half 自动选取压力集中的那侧。(2026-08-27)
 */
static void array_matrix(const uint8_t *data_704, uint8_t is_right_person)
{
    int i, j;
    for (i = 0; i < ROWS; i++)
    {
        for (j = 0; j < COLS; j++)
        {
            /* 右侧人身体在列16~31，清零列0~15；左侧人身体在列0~15，清零列16~31 */
            if (is_right_person)
                s_matrix_704[i][j] = (j >= HALF_COLS) ? (float)data_704[i * COLS + j] : 0.0f;
            else
                s_matrix_704[i][j] = (j < HALF_COLS) ? (float)data_704[i * COLS + j] : 0.0f;
        }
    }
}

/**
 * @brief 自动选取压力集中的半区，写入 s_half_frame[22][16]
 * @return 该半区总压力
 * (2026-07-21)
 */
static float select_body_half(void)
{
    int i, j;
    float left_sum = 0.0f, right_sum = 0.0f;

    for (i = 0; i < ROWS; i++)
    {
        for (j = 0; j < HALF_COLS; j++)
            left_sum += s_matrix_704[i][j];
        for (j = HALF_COLS; j < COLS; j++)
            right_sum += s_matrix_704[i][j];
    }

    if (left_sum >= right_sum)
    {
        for (i = 0; i < ROWS; i++)
            for (j = 0; j < HALF_COLS; j++)
                s_half_frame[i][j] = s_matrix_704[i][j];
        return left_sum;
    }
    else
    {
        for (i = 0; i < ROWS; i++)
            for (j = 0; j < HALF_COLS; j++)
                s_half_frame[i][j] = s_matrix_704[i][HALF_COLS + j];
        return right_sum;
    }
}

/**
 * @brief 计算7维归一化中心矩特征，写入 feat[7]
 *
 * 矩阶数顺序与 caiji/extract_moment_features.py::normalized_central_moments
 * (max_order=3) 完全一致：(0,2),(0,3),(1,1),(1,2),(2,0),(2,1),(3,0)
 * (2026-07-21)
 */
static void compute_moment_features(float total, float *feat)
{
    int i, j;
    float cx = 0.0f, cy = 0.0f;

    for (i = 0; i < ROWS; i++)
    {
        for (j = 0; j < HALF_COLS; j++)
        {
            float v = s_half_frame[i][j];
            cx += (float)j * v;
            cy += (float)i * v;
        }
    }
    cx /= total;
    cy /= total;

    float mu02 = 0.0f, mu03 = 0.0f, mu11 = 0.0f, mu12 = 0.0f;
    float mu20 = 0.0f, mu21 = 0.0f, mu30 = 0.0f;

    for (i = 0; i < ROWS; i++)
    {
        float dy  = (float)i - cy;
        float dy2 = dy * dy;
        float dy3 = dy2 * dy;
        for (j = 0; j < HALF_COLS; j++)
        {
            float v   = s_half_frame[i][j];
            float dx  = (float)j - cx;
            float dx2 = dx * dx;
            float dx3 = dx2 * dx;

            mu02 += dy2 * v;
            mu03 += dy3 * v;
            mu11 += dx * dy * v;
            mu12 += dx * dy2 * v;
            mu20 += dx2 * v;
            mu21 += dx2 * dy * v;
            mu30 += dx3 * v;
        }
    }

    float total_2_0 = total * total;
    float total_2_5 = total_2_0 * sqrtf(total);

    feat[0] = mu02 / total_2_0;   /* (0,2) */
    feat[1] = mu03 / total_2_5;   /* (0,3) */
    feat[2] = mu11 / total_2_0;   /* (1,1) */
    feat[3] = mu12 / total_2_5;   /* (1,2) */
    feat[4] = mu20 / total_2_0;   /* (2,0) */
    feat[5] = mu21 / total_2_5;   /* (2,1) */
    feat[6] = mu30 / total_2_5;   /* (3,0) */
}

/**
 * @brief libsvm One-vs-One 投票解码 (2026-07-21)
 */
static int8_t ovo_vote(const float *kernel_values, float *confidence)
{
    int starts[DUAL_N_CLASSES];
    int ends[DUAL_N_CLASSES];
    int c, acc = 0;
    for (c = 0; c < DUAL_N_CLASSES; c++)
    {
        starts[c] = acc;
        acc += (int)g_dual_svm_n_support[c];
        ends[c] = acc;
    }

    float votes[DUAL_N_CLASSES] = {0.0f, 0.0f, 0.0f};
    int pair = 0;
    int i, j, k;

    for (i = 0; i < DUAL_N_CLASSES; i++)
    {
        for (j = i + 1; j < DUAL_N_CLASSES; j++)
        {
            float sum_i = 0.0f, sum_j = 0.0f;

            for (k = starts[i]; k < ends[i]; k++)
                sum_i += g_dual_svm_dual_coef[j - 1][k] * kernel_values[k];
            for (k = starts[j]; k < ends[j]; k++)
                sum_j += g_dual_svm_dual_coef[i][k] * kernel_values[k];

            float score = sum_i + sum_j + g_dual_svm_intercept[pair];
            if (score > 0.0f)
                votes[i] += 1.0f;
            else
                votes[j] += 1.0f;

            pair++;
        }
    }

    int8_t best = 0;
    for (c = 1; c < DUAL_N_CLASSES; c++)
        if (votes[c] > votes[best])
            best = (int8_t)c;
    if (confidence) *confidence = votes[best] / 2.0f; /* 3类OVO中胜者最多2票 */
    return best;
}

/**
 * @brief 对单帧 22x32 压力矩阵进行三姿势分类
 * @param data_704        Origin_MattressData[704]（行主序，22行×32列）
 * @param is_right_person 1=右侧人（取列16~31），0=左侧人（取列0~15）
 * @return 0=仰卧, 1=左侧卧, 2=右侧卧, -1=无接触
 * (2026-08-27)
 */
int8_t Posture_SVM_RBF_Classify(const uint8_t *data_704, uint8_t is_right_person)
{
    array_matrix(data_704, is_right_person);

    float total = select_body_half();

    if (total <= 0.0f)
        return (int8_t)(-1);

    float feat[DUAL_N_FEATURES];
    compute_moment_features(total, feat);

    /* StandardScaler (2026-07-21) */
    float scaled[DUAL_N_FEATURES];
    int i;
    for (i = 0; i < DUAL_N_FEATURES; i++)
        scaled[i] = (feat[i] - g_dual_svm_scaler_mean[i]) / g_dual_svm_scaler_scale[i];

    /* RBF核 (2026-07-21) */
    int sv;
    for (sv = 0; sv < DUAL_SVM_N_TOTAL_SV; sv++)
    {
        float sq_dist = 0.0f;
        for (i = 0; i < DUAL_N_FEATURES; i++)
        {
            float d = scaled[i] - g_dual_svm_support_vectors[sv][i];
            sq_dist += d * d;
        }
        s_kernel_values[sv] = expf(-DUAL_SVM_GAMMA * sq_dist);
    }

    int8_t label = ovo_vote(s_kernel_values, NULL);

    //POST_LOG("SVM_DBG %s feat=[%d %d %d %d %d %d %d] scaled=[%d %d %d %d %d %d %d] label=%d",
      //  is_right_person ? "R" : "L",
      //  (int)(feat[0]*1e6f), (int)(feat[1]*1e6f), (int)(feat[2]*1e6f), (int)(feat[3]*1e6f),
      //  (int)(feat[4]*1e6f), (int)(feat[5]*1e6f), (int)(feat[6]*1e6f),
      //  (int)(scaled[0]*100), (int)(scaled[1]*100), (int)(scaled[2]*100),
      //  (int)(scaled[3]*100), (int)(scaled[4]*100), (int)(scaled[5]*100), (int)(scaled[6]*100),
      //  (int)label);

    return label;
}

int8_t Posture_Dual_Classify(const uint8_t *data_704, uint8_t is_right_person,
                            float lr_probs[3], float *svm_confidence,
                            uint8_t *model_conflict)
{
    float feat[DUAL_N_FEATURES], lr_scaled[DUAL_N_FEATURES];
    float logits[DUAL_N_CLASSES], max_logit, denom = 0.0f;
    int i, c;
    int8_t lr_label = 0;

    array_matrix(data_704, is_right_person);
    float total = select_body_half();
    if (model_conflict) *model_conflict = 0u;
    if (total <= 0.0f) return -1;
    compute_moment_features(total, feat);

    for (i = 0; i < DUAL_N_FEATURES; i++)
        lr_scaled[i] = (feat[i] - g_dual_lr_scaler_mean[i]) / g_dual_lr_scaler_scale[i];
    for (c = 0; c < DUAL_N_CLASSES; c++) {
        logits[c] = g_dual_lr_intercept[c];
        for (i = 0; i < DUAL_N_FEATURES; i++) logits[c] += g_dual_lr_coef[c][i] * lr_scaled[i];
        if (c == 0 || logits[c] > logits[lr_label]) lr_label = (int8_t)c;
    }
    max_logit = logits[lr_label];
    for (c = 0; c < DUAL_N_CLASSES; c++) { lr_probs[c] = expf(logits[c] - max_logit); denom += lr_probs[c]; }
    for (c = 0; c < DUAL_N_CLASSES; c++) lr_probs[c] /= denom;

    /* 使用同一特征再次执行SVM缩放/核计算；输出OVO票数置信度(0.5或1.0)。
     * 该值是复核强度，不冒充概率校准值。 */
    float svm_scaled[DUAL_N_FEATURES];
    for (i = 0; i < DUAL_N_FEATURES; i++)
        svm_scaled[i] = (feat[i] - g_dual_svm_scaler_mean[i]) / g_dual_svm_scaler_scale[i];
    for (int sv = 0; sv < DUAL_SVM_N_TOTAL_SV; sv++) {
        float sq_dist = 0.0f;
        for (i = 0; i < DUAL_N_FEATURES; i++) {
            float d = svm_scaled[i] - g_dual_svm_support_vectors[sv][i];
            sq_dist += d * d;
        }
        s_kernel_values[sv] = expf(-DUAL_SVM_GAMMA * sq_dist);
    }
    int8_t svm_label = ovo_vote(s_kernel_values, svm_confidence);
    if (model_conflict) *model_conflict = 0u;

    if (svm_label == lr_label) {
        /* 双模型一致：沿用LR的softmax概率进入EMA。 */
        POST_LOG("DUAL_RESULT lr=%d svm=%d selected=%d status=agree",
                 (int)lr_label, (int)svm_label, (int)lr_label);
        return lr_label;
    }

    /* 两类已验证的特殊冲突定向处理：
     *   LR=1, SVM=0：采用LR类别及LR概率（左侧卧优先保留LR判断）；
     *   LR=0, SVM=2：采用SVM类别，概率用SVM类别one-hot表示。
     * 其余冲突仍保持不确定，不进入EMA。 */
    if (lr_label == 1 && svm_label == 0) {
        POST_LOG("DUAL_RESULT lr=1 svm=0 selected=1 status=override_lr");
        return lr_label;
    }
    if (lr_label == 0 && svm_label == 2) {
        for (c = 0; c < DUAL_N_CLASSES; c++) lr_probs[c] = 0.0f;
        lr_probs[2] = 1.0f;
        POST_LOG("DUAL_RESULT lr=0 svm=2 selected=2 status=override_svm");
        return svm_label;
    }

    if (model_conflict) *model_conflict = 1u;
    POST_LOG("DUAL_RESULT lr=%d svm=%d selected=%d status=uncertain",
             (int)lr_label, (int)svm_label, (int)lr_label);
    return lr_label;
}

int8_t Posture_LR_Classify(const uint8_t *data_704, uint8_t is_right_person,
                           float lr_probs[3], float *svm_confidence,
                           uint8_t *model_conflict)
{
    float feat[LR_N_FEATURES], scaled[LR_N_FEATURES];
    float logits[LR_N_CLASSES], max_logit = 0.0f, denom = 0.0f;
    int i, c;
    int8_t label = 0;

    array_matrix(data_704, is_right_person);
    float total = select_body_half();
    if (lr_probs) for (c = 0; c < LR_N_CLASSES; c++) lr_probs[c] = 0.0f;
    if (svm_confidence) *svm_confidence = 0.0f;
    if (model_conflict) *model_conflict = 0u;
    if (total <= 0.0f) return -1;
    compute_moment_features(total, feat);
    for (i = 0; i < LR_N_FEATURES; i++)
        scaled[i] = (feat[i] - g_lr_update_scaler_mean[i]) / g_lr_update_scaler_scale[i];
    for (c = 0; c < LR_N_CLASSES; c++) {
        logits[c] = g_lr_update_intercept[c];
        for (i = 0; i < LR_N_FEATURES; i++)
            logits[c] += g_lr_update_coef[c][i] * scaled[i];
        if (c == 0 || logits[c] > max_logit) {
            max_logit = logits[c];
            label = (int8_t)c;
        }
    }
    for (c = 0; c < LR_N_CLASSES; c++) {
        lr_probs[c] = expf(logits[c] - max_logit);
        denom += lr_probs[c];
    }
    for (c = 0; c < LR_N_CLASSES; c++) lr_probs[c] /= denom;
    POST_LOG("LR_UPDATE side=%d label=%d p=[%d%% %d%% %d%%]",
             (int)is_right_person, (int)label,
             (int)(lr_probs[0] * 100.0f), (int)(lr_probs[1] * 100.0f),
             (int)(lr_probs[2] * 100.0f));
    return label;
}

int8_t Posture_Classify(const uint8_t *data_704, uint8_t is_right_person,
                        float lr_probs[3], float *svm_confidence,
                        uint8_t *model_conflict)
{
#if POSTURE_CLASSIFIER_USE_LR
    return Posture_LR_Classify(data_704, is_right_person, lr_probs,
                               svm_confidence, model_conflict);
#else
    return Posture_Dual_Classify(data_704, is_right_person, lr_probs,
                                 svm_confidence, model_conflict);
#endif
}
