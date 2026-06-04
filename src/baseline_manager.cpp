/**
 * @file baseline_manager.cpp
 * @brief 基线追踪与自适应阈值管理实现
 * @version 1.0
 */

#include "baseline_manager.h"
#include "config_manager.h"
#include <Preferences.h>
#include <math.h>

static const char *TAG = "BASELINE";

// EMA 平滑系数：越小越慢，抗干扰越强
// 0.02 ≈ 50 个样本收敛 95%，约 50 分钟（每分钟采样一次）
static const float EMA_ALPHA = 0.02f;

// 至少需要 30 个样本才标记基线有效（约 30 分钟）
static const uint16_t MIN_SAMPLES = 30;

// 默认倍数
static const float DEFAULT_VEL_MULT = 2.0f;
static const float DEFAULT_KURT_MULT = 1.5f;

// 温度感知默认值
static const float DEFAULT_TEMP_TOLERANCE = 8.0f;  // 温度容差 (°C)
static const float FAST_LEARNING_ALPHA = 0.005f;    // 超出范围时的降速学习 α

static BaselineData g_baseline;
static Preferences baseline_prefs;

// 最近一次采样温度（供 Task 5 温漂补偿使用）
static float g_last_temperature = 0.0f;

void baseline_init(void) {
    baseline_prefs.begin("vibe-baseline", false);

    size_t len = baseline_prefs.getBytesLength("bl");
    if (len == sizeof(BaselineData)) {
        baseline_prefs.getBytes("bl", &g_baseline, sizeof(BaselineData));
        Serial.printf("[%s] 从 NVS 加载基线: V=%.2f K=%.2f samples=%d valid=%d mult=%.1f/%.1f\n",
                      TAG, g_baseline.bl_velocity, g_baseline.bl_kurtosis,
                      g_baseline.samples, g_baseline.valid,
                      g_baseline.vel_multiplier, g_baseline.kurt_multiplier);
    } else {
        // 初始化默认值
        memset(&g_baseline, 0, sizeof(BaselineData));
        g_baseline.enabled = 1;  // 默认启用
        g_baseline.vel_multiplier = DEFAULT_VEL_MULT;
        g_baseline.kurt_multiplier = DEFAULT_KURT_MULT;
        g_baseline.temp_tolerance = DEFAULT_TEMP_TOLERANCE;
        Serial.printf("[%s] 使用默认基线（未学习）\n", TAG);
    }
}

void baseline_update(float max_velocity, float max_kurtosis, uint8_t alarm_status, float temperature) {
    // 记录温度（供未来 Task 5 温漂补偿使用）
    g_last_temperature = temperature;

    // 仅在正常状态下学习，避免把异常数据混入基线
    if (alarm_status != 0x00) return;  // ALARM_STATUS_NORMAL = 0

    // 过滤异常值：速度 < 0.01 或 > 50 认为是噪声/故障
    if (max_velocity < 0.01f || max_velocity > 50.0f) return;
    if (max_kurtosis < 1.0f || max_kurtosis > 50.0f) return;

    // 温度感知学习逻辑
    bool should_learn = true;
    float current_alpha = EMA_ALPHA;
    
    // 首次学习时初始化温度范围
    if (g_baseline.samples == 0) {
        g_baseline.bl_velocity = max_velocity;
        g_baseline.bl_kurtosis = max_kurtosis;
        // 初始化温度字段（仅当温度有效时）
        if (temperature != 0.0f) {
            g_baseline.bl_temp = temperature;
            g_baseline.temp_min = temperature;
            g_baseline.temp_max = temperature;
        }
        // 如果温度字段未初始化（来自旧版 NVS），设置默认容差
        if (g_baseline.temp_tolerance == 0.0f) {
            g_baseline.temp_tolerance = DEFAULT_TEMP_TOLERANCE;
        }
    } else {
        // 温度范围判断（仅当温度有效时）
        if (temperature != 0.0f && g_baseline.temp_min != 0.0f && g_baseline.temp_max != 0.0f) {
            float tolerance = g_baseline.temp_tolerance;
            float temp_low = g_baseline.temp_min - tolerance;
            float temp_high = g_baseline.temp_max + tolerance;
            float temp_low_2x = g_baseline.temp_min - tolerance * 2.0f;
            float temp_high_2x = g_baseline.temp_max + tolerance * 2.0f;
            
            if (temperature >= temp_low && temperature <= temp_high) {
                // 温度在历史范围内：正常学习
                current_alpha = EMA_ALPHA;
                // 更新温度范围（允许扩展）
                if (temperature < g_baseline.temp_min) {
                    g_baseline.temp_min = temperature;
                }
                if (temperature > g_baseline.temp_max) {
                    g_baseline.temp_max = temperature;
                }
            } else if (temperature >= temp_low_2x && temperature <= temp_high_2x) {
                // 温度超出范围但接近：降速学习
                current_alpha = FAST_LEARNING_ALPHA;
                // 更新温度范围（允许扩展）
                if (temperature < g_baseline.temp_min) {
                    g_baseline.temp_min = temperature;
                }
                if (temperature > g_baseline.temp_max) {
                    g_baseline.temp_max = temperature;
                }
            } else {
                // 温度严重超出范围：暂停学习
                should_learn = false;
                Serial.printf("[%s] 温度超出范围 (%.1f°C)，暂停基线学习 (范围: %.1f~%.1f°C)\n",
                              TAG, temperature, g_baseline.temp_min, g_baseline.temp_max);
            }
        } else if (temperature != 0.0f && (g_baseline.temp_min == 0.0f || g_baseline.temp_max == 0.0f)) {
            // 温度未初始化（来自旧版 NVS），首次学习时设置
            g_baseline.bl_temp = temperature;
            g_baseline.temp_min = temperature;
            g_baseline.temp_max = temperature;
        }
        
        // 如果允许学习，执行 EMA 更新
        if (should_learn) {
            g_baseline.bl_velocity = current_alpha * max_velocity + (1.0f - current_alpha) * g_baseline.bl_velocity;
            g_baseline.bl_kurtosis = current_alpha * max_kurtosis + (1.0f - current_alpha) * g_baseline.bl_kurtosis;
        }
    }

    g_baseline.samples++;
    if (g_baseline.samples >= MIN_SAMPLES && !g_baseline.valid) {
        g_baseline.valid = 1;
        Serial.printf("[%s] 基线生效! V=%.2f mm/s, K=%.2f (经过 %d 个样本)\n",
                      TAG, g_baseline.bl_velocity, g_baseline.bl_kurtosis, g_baseline.samples);
    }

    // 每 10 个样本持久化一次（避免频繁写 NVS）
    if (g_baseline.samples % 10 == 0) {
        baseline_prefs.putBytes("bl", &g_baseline, sizeof(BaselineData));
    }

    if (g_baseline.valid) {
        Serial.printf("[%s] 基线更新: V=%.2f→阈值%.2f | K=%.2f→阈值%.2f\n",
                      TAG, g_baseline.bl_velocity, baseline_get_velocity_threshold(),
                      g_baseline.bl_kurtosis, baseline_get_kurtosis_threshold());
    }
}

float baseline_get_velocity_threshold(void) {
    if (!g_baseline.valid) {
        return g_config.velocity_threshold;  // 基线未生效，用固定阈值
    }
    float adaptive = g_baseline.bl_velocity * g_baseline.vel_multiplier;
    // 取固定阈值和自适应阈值中的较大者（安全兜底）
    return fmaxf(g_config.velocity_threshold, adaptive);
}

float baseline_get_kurtosis_threshold(void) {
    if (!g_baseline.valid) {
        return g_config.kurtosis_threshold;
    }
    float adaptive = g_baseline.bl_kurtosis * g_baseline.kurt_multiplier;
    return fmaxf(g_config.kurtosis_threshold, adaptive);
}

void baseline_reset(void) {
    memset(&g_baseline, 0, sizeof(BaselineData));
    g_baseline.vel_multiplier = DEFAULT_VEL_MULT;
    g_baseline.kurt_multiplier = DEFAULT_KURT_MULT;
    g_baseline.temp_tolerance = DEFAULT_TEMP_TOLERANCE;
    baseline_prefs.putBytes("bl", &g_baseline, sizeof(BaselineData));
    Serial.printf("[%s] 基线已重置\n", TAG);
}

void baseline_set_multipliers(float vel_mult, float kurt_mult) {
    if (vel_mult >= 1.1f && vel_mult <= 10.0f) {
        g_baseline.vel_multiplier = vel_mult;
    }
    if (kurt_mult >= 1.1f && kurt_mult <= 10.0f) {
        g_baseline.kurt_multiplier = kurt_mult;
    }
    baseline_prefs.putBytes("bl", &g_baseline, sizeof(BaselineData));
    Serial.printf("[%s] 倍数更新: V×%.1f K×%.1f\n", TAG,
                  g_baseline.vel_multiplier, g_baseline.kurt_multiplier);
}

const BaselineData* baseline_get_data(void) {
    return &g_baseline;
}

bool baseline_is_valid(void) {
    return g_baseline.valid != 0;
}

void baseline_set_enabled(bool enabled) {
    g_baseline.enabled = enabled ? 1 : 0;
    baseline_prefs.putBytes("bl", &g_baseline, sizeof(BaselineData));
    Serial.printf("[%s] 自适应阈值 %s\n", TAG, enabled ? "启用" : "禁用");
}

bool baseline_is_enabled(void) {
    return g_baseline.enabled != 0;
}

float baseline_get_last_temperature(void) {
    return g_last_temperature;
}
