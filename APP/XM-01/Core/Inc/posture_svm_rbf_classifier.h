/**
 * posture_svm_rbf_classifier.h
 * 基于体型无关矩特征(7维) + SVM-RBF的三姿势分类器接口。
 * 模型参数由 caiji/export_dual_model_to_c.py 生成，存于 posture_dual_params.h。
 *
 * 当前部署模型为 7 维中心矩 + LR/SVM-RBF 双模型，参数存储在
 * posture_dual_params.h 中，STM32F405 1MB Flash 可容纳。
 *
 * 推理链路（全部 float32，STM32F405 FPU 原生支持）：
 *   Origin_MattressData[704]（22x32，已经过 C 端 preprocess_848_to_704）
 *     → 按人员位置清零对侧半区 → 7维归一化中心矩特征
 *     → LR 主判定 + SVM-RBF(libsvm One-vs-One投票)复核
 *     → int8_t 标签 {0=仰卧, 1=左侧卧, 2=右侧卧, -1=无接触}
 *
 * 注意：C 与 Python 的左右显示坐标约定相反，这是传感器物理布局与训练数据
 *       预处理约定共同决定的，不能在调用层再次交换左右。
 * (2026-07-21)
 */

#ifndef POSTURE_SVM_RBF_CLASSIFIER_H
#define POSTURE_SVM_RBF_CLASSIFIER_H

#include <stdint.h>

/* 1=使用清理后重新训练的LR；0=保留当前LR+SVM双模型路径。 */
#ifndef POSTURE_CLASSIFIER_USE_LR
#define POSTURE_CLASSIFIER_USE_LR 1
#endif

/**
 * @brief 对单帧 22x32 压力矩阵进行三姿势分类
 * @param data_704        Origin_MattressData[704]（行主序，22行×32列）
 * @param is_right_person 1=右侧人（取列16~31），0=左侧人（取列0~15）
 * @return 0=仰卧, 1=左侧卧, 2=右侧卧, -1=无接触
 * (2026-08-27)
 */
int8_t Posture_SVM_RBF_Classify(const uint8_t *data_704, uint8_t is_right_person);

/* LR主判定 + SVM复核。
 * 特殊冲突 LR=1/SVM=0 采用LR，LR=0/SVM=2采用SVM；其余冲突
 * model_conflict=1，由上层作为POSTURE_UNCERTAIN处理。 */
int8_t Posture_Dual_Classify(const uint8_t *data_704, uint8_t is_right_person,
                            float lr_probs[3], float *svm_confidence,
                            uint8_t *model_conflict);

/* 清理后数据重训的LR单模型入口；参数接口与双模型一致，便于上层状态机不变。 */
int8_t Posture_LR_Classify(const uint8_t *data_704, uint8_t is_right_person,
                           float lr_probs[3], float *svm_confidence,
                           uint8_t *model_conflict);

/* 统一分类节点：默认LR，宏为0时回退到原双模型。 */
int8_t Posture_Classify(const uint8_t *data_704, uint8_t is_right_person,
                        float lr_probs[3], float *svm_confidence,
                        uint8_t *model_conflict);

#endif /* POSTURE_SVM_RBF_CLASSIFIER_H */
