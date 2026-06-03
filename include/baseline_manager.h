/**
 * @file baseline_manager.h
 * @brief 基线追踪与自适应阈值管理
 * @version 1.0
 *
 * 功能：
 * - EMA（指数移动平均）追踪设备正常运行时的速度/峭度基线
 * - 自适应阈值 = 基线 × 倍数
 * - NVS 持久化存储基线数据
 * - 仅在非报警状态下更新基线（避免学习异常数据）
 */

#ifndef BASELINE_MANAGER_H
#define BASELINE_MANAGER_H

#include <Arduino.h>
#include <stdint.h>

// 基线数据结构（NVS 持久化）
typedef struct {
    float bl_velocity;          // 速度基线 EMA (mm/s)
    float bl_kurtosis;          // 峭度基线 EMA
    uint16_t samples;           // 已采集样本数
    uint8_t valid;              // 基线是否有效 (0/1)
    uint8_t enabled;            // 自适应阈值是否启用 (0/1)
    float vel_multiplier;       // 速度阈值倍数 (默认 2.0)
    float kurt_multiplier;      // 峭度阈值倍数 (默认 1.5)
} BaselineData;

/**
 * @brief 初始化基线管理器，从 NVS 加载数据
 */
void baseline_init(void);

/**
 * @brief 更新基线（每轮采样后调用）
 * @param max_velocity 本轮三轴最大速度
 * @param max_kurtosis 本轮三轴最大峭度
 * @param alarm_status 本轮报警状态（仅 NORMAL 时更新基线）
 */
void baseline_update(float max_velocity, float max_kurtosis, uint8_t alarm_status);

/**
 * @brief 获取自适应速度阈值
 * @return max(固定阈值, 基线 × 倍数)
 */
float baseline_get_velocity_threshold(void);

/**
 * @brief 获取自适应峭度阈值
 * @return max(固定阈值, 基线 × 倍数)
 */
float baseline_get_kurtosis_threshold(void);

/**
 * @brief 重置基线数据
 */
void baseline_reset(void);

/**
 * @brief 设置阈值倍数
 */
void baseline_set_multipliers(float vel_mult, float kurt_mult);

/**
 * @brief 获取基线数据（供 API 返回）
 */
const BaselineData* baseline_get_data(void);

/**
 * @brief 基线是否已生效
 */
bool baseline_is_valid(void);

/**
 * @brief 启用/禁用自适应阈值
 */
void baseline_set_enabled(bool enabled);

/**
 * @brief 自适应阈值是否启用
 */
bool baseline_is_enabled(void);

#endif // BASELINE_MANAGER_H
