/**
 * @file temp_calib_manager.h
 * @brief 温度校准管理器 — 上电静态零偏校准 + 温度-零偏补偿
 * @version 1.0
 *
 * 功能：
 * - 上电静态零偏校准：连续采样 N 帧，取均值作为 bias_base
 *   振动检测保护：单帧标准差 > 5mg 时跳过该帧
 * - 温度-零偏补偿：bias(T) = bias_base + k1*(T-T_ref) + k2*(T-T_ref)²
 * - 在线学习：非报警状态下用 EMA 微调 k1
 * - NVS 持久化：校准系数断电不丢失
 */

#ifndef TEMP_CALIB_MANAGER_H
#define TEMP_CALIB_MANAGER_H

#include <Arduino.h>
#include <stdint.h>

// =====================================================
// 校准状态机
// =====================================================
typedef enum {
    TEMP_CALIB_IDLE,        // 未开始校准
    TEMP_CALIB_RUNNING,     // 校准中（采集校准帧）
    TEMP_CALIB_DONE,        // 校准完成
    TEMP_CALIB_FAILED       // 校准失败（3次重试后）
} TempCalibState;

// =====================================================
// NVS 持久化数据结构
// =====================================================
typedef struct {
    float bias_base_x;          // X轴基础零偏 (g)
    float bias_base_y;          // Y轴基础零偏 (g)
    float bias_base_z;          // Z轴基础零偏 (g)
    float k1_x, k1_y, k1_z;    // 一阶温漂系数 (g/°C)
    float k2_x, k2_y, k2_z;    // 二阶温漂系数 (g/°C²)
    float T_ref;                // 参考温度 (°C)
    uint8_t valid;              // 校准数据是否有效 (0/1)
    uint16_t learn_count;       // 在线学习累计样本数
} TempCalibData;

// =====================================================
// 校准参数常量
// =====================================================

// 上电校准参数
#define TEMP_CALIB_NUM_FRAMES       50      // 校准所需有效帧数
#define TEMP_CALIB_VIB_THRESHOLD    0.005f  // 振动检测阈值 (g)，> 5mg 判定有振动
#define TEMP_CALIB_MAX_RETRIES      3       // 最大重试次数
#define TEMP_CALIB_RETRY_DELAY_MS   5000    // 重试间隔 (ms)
#define TEMP_CALIB_MAX_VIB_FRAMES   50      // 单次尝试最大帧数（全被振动污染则失败）

// 在线学习参数
#define TEMP_CALIB_LEARN_ALPHA      0.01f   // EMA 学习系数
#define TEMP_CALIB_PERSIST_INTERVAL 100     // 每 N 个学习样本持久化一次

// ICM-42607 数据手册典型值
#define TEMP_CALIB_DEFAULT_K1       -0.005f // 默认一阶温漂系数 (g/°C) = -0.5mg/°C
#define TEMP_CALIB_DEFAULT_K2       0.0f    // 默认二阶温漂系数 (g/°C²)

// =====================================================
// 公共接口
// =====================================================

/**
 * @brief 初始化温度校准管理器，从 NVS 加载已有校准数据
 */
void temp_calib_init(void);

/**
 * @brief 启动上电校准流程（异步，状态机推进）
 * 调用后状态变为 TEMP_CALIB_RUNNING
 */
void temp_calib_start(void);

/**
 * @brief 喂入一帧加速度数据用于校准
 * @param ax 本帧 X 轴加速度均值 (g)
 * @param ay 本帧 Y 轴加速度均值 (g)
 * @param az 本帧 Z 轴加速度均值 (g)
 * @param frame_std 本帧加速度标准差 (g)，用于振动检测
 * @param temperature 本帧温度 (°C)
 *
 * 仅在状态为 TEMP_CALIB_RUNNING 时处理数据。
 * 标准差 > 5mg 的帧被跳过（振动污染保护）。
 * 累积 50 个有效帧后完成校准。
 */
void temp_calib_feed_frame(float ax, float ay, float az,
                           float frame_std, float temperature);

/**
 * @brief 获取当前校准状态
 */
TempCalibState temp_calib_get_state(void);

/**
 * @brief 获取 X 轴当前温度下的零偏补偿值
 * @param temperature 当前温度 (°C)
 * @return X 轴零偏 (g)，bias(T) = bias_base + k1*(T-T_ref) + k2*(T-T_ref)²
 */
float temp_calib_get_x_bias(float temperature);

/**
 * @brief 获取 Y 轴当前温度下的零偏补偿值
 * @param temperature 当前温度 (°C)
 * @return Y 轴零偏 (g)
 */
float temp_calib_get_y_bias(float temperature);

/**
 * @brief 获取 Z 轴当前温度下的零偏补偿值
 * @param temperature 当前温度 (°C)
 * @return Z 轴零偏 (g)
 */
float temp_calib_get_z_bias(float temperature);

/**
 * @brief 在线学习：根据观测数据微调温漂系数
 * @param observed_mean_x 本帧观测 X 轴均值 (g)
 * @param observed_mean_y 本帧观测 Y 轴均值 (g)
 * @param observed_mean_z 本帧观测 Z 轴均值 (g)
 * @param temperature 本帧温度 (°C)
 * @param alarm_status 本帧报警状态（仅 NORMAL 时学习）
 *
 * 计算残余零偏 bias_residual = observed_mean - bias_theoretical
 * 用 EMA 更新 k1: k1 += alpha * bias_residual / (T - T_ref)
 */
void temp_calib_learn(float observed_mean_x, float observed_mean_y,
                       float observed_mean_z,
                       float temperature, uint8_t alarm_status);

/**
 * @brief 获取校准数据（供 API 返回）
 */
const TempCalibData* temp_calib_get_data(void);

/**
 * @brief 校准是否已完成（有效校准数据可用）
 */
bool temp_calib_is_valid(void);

/**
 * @brief 重置校准数据，触发重新校准
 */
void temp_calib_reset(void);

/**
 * @brief 获取校准进度信息（供调试/API 使用）
 * @param[out] valid_frames 已采集有效帧数
 * @param[out] total_frames 目标帧数
 * @param[out] retry_count 当前重试次数
 */
void temp_calib_get_progress(uint16_t *valid_frames, uint16_t *total_frames,
                              uint8_t *retry_count);

#endif // TEMP_CALIB_MANAGER_H
