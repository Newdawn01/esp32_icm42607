/**
 * @file temp_calib_manager.cpp
 * @brief 温度校准管理器实现
 * @version 1.0
 *
 * 上电静态零偏校准 + 温度-零偏补偿 + 在线学习
 */

#include "temp_calib_manager.h"
#include <Preferences.h>
#include <math.h>

static const char *TAG = "TEMP_CALIB";

// =====================================================
// 模块内部状态
// =====================================================
static TempCalibData g_calib;
static TempCalibState g_state = TEMP_CALIB_IDLE;
static Preferences calib_prefs;

// 校准帧累积缓冲区（运行时，非 NVS 持久化）
static float calib_sum_x = 0.0f;
static float calib_sum_y = 0.0f;
static float calib_sum_z = 0.0f;
static float calib_sum_temp = 0.0f;
static uint16_t calib_valid_frames = 0;    // 已采集有效帧数
static uint16_t calib_total_frames = 0;    // 本次尝试已检查的帧数（含跳过）
static uint8_t calib_retry_count = 0;      // 当前重试次数
static unsigned long calib_retry_time = 0; // 上次失败时间（用于间隔等待）

// =====================================================
// 内部辅助函数
// =====================================================

/**
 * @brief 计算单轴温度补偿零偏
 * bias(T) = bias_base + k1*(T-T_ref) + k2*(T-T_ref)²
 */
static float compute_bias(float bias_base, float k1, float k2,
                          float T_ref, float temperature) {
    float dT = temperature - T_ref;
    return bias_base + k1 * dT + k2 * dT * dT;
}

/**
 * @brief 初始化 TempCalibData 为默认值
 */
static void calib_set_defaults(TempCalibData *data) {
    memset(data, 0, sizeof(TempCalibData));
    data->k1_x = TEMP_CALIB_DEFAULT_K1;
    data->k1_y = TEMP_CALIB_DEFAULT_K1;
    data->k1_z = TEMP_CALIB_DEFAULT_K1;
    data->k2_x = TEMP_CALIB_DEFAULT_K2;
    data->k2_y = TEMP_CALIB_DEFAULT_K2;
    data->k2_z = TEMP_CALIB_DEFAULT_K2;
    data->T_ref = 25.0f;  // 默认参考温度 25°C
    data->valid = 0;
    data->learn_count = 0;
}

/**
 * @brief 持久化校准数据到 NVS
 */
static void calib_persist(void) {
    calib_prefs.putBytes("calib", &g_calib, sizeof(TempCalibData));
}

// =====================================================
// 公共接口实现
// =====================================================

void temp_calib_init(void) {
    calib_prefs.begin("vibe-calib", false);

    size_t len = calib_prefs.getBytesLength("calib");
    if (len == sizeof(TempCalibData)) {
        calib_prefs.getBytes("calib", &g_calib, sizeof(TempCalibData));
        Serial.printf("[%s] 从 NVS 加载校准: valid=%d T_ref=%.1f bias=[%.4f,%.4f,%.4f] k1=[%.5f,%.5f,%.5f] learn=%d\n",
                      TAG, g_calib.valid, g_calib.T_ref,
                      g_calib.bias_base_x, g_calib.bias_base_y, g_calib.bias_base_z,
                      g_calib.k1_x, g_calib.k1_y, g_calib.k1_z,
                      g_calib.learn_count);
    } else {
        calib_set_defaults(&g_calib);
        calib_persist();
        Serial.printf("[%s] 使用默认校准值（k1=%.3f g/°C, T_ref=%.1f°C）\n",
                      TAG, TEMP_CALIB_DEFAULT_K1, g_calib.T_ref);
    }

    g_state = TEMP_CALIB_IDLE;
}

void temp_calib_start(void) {
    // 重置校准帧累积
    calib_sum_x = 0.0f;
    calib_sum_y = 0.0f;
    calib_sum_z = 0.0f;
    calib_sum_temp = 0.0f;
    calib_valid_frames = 0;
    calib_total_frames = 0;
    calib_retry_count = 0;

    g_state = TEMP_CALIB_RUNNING;
    Serial.printf("[%s] 上电校准启动：目标 %d 帧，振动阈值 %.3f g\n",
                  TAG, TEMP_CALIB_NUM_FRAMES, TEMP_CALIB_VIB_THRESHOLD);
}

void temp_calib_feed_frame(float ax, float ay, float az,
                           float frame_std, float temperature) {
    // 仅在校准运行中处理
    if (g_state != TEMP_CALIB_RUNNING) return;

    calib_total_frames++;

    // 振动检测保护：标准差 > 阈值时跳过该帧
    if (frame_std > TEMP_CALIB_VIB_THRESHOLD) {
        Serial.printf("[%s] 帧跳过：振动检测 std=%.4f g > 阈值 %.3f g (帧 %d/%d)\n",
                      TAG, frame_std, TEMP_CALIB_VIB_THRESHOLD,
                      calib_total_frames, TEMP_CALIB_NUM_FRAMES);
        // 检查是否本次尝试已消耗太多帧（全被振动污染）
        if (calib_total_frames >= TEMP_CALIB_MAX_VIB_FRAMES &&
            calib_valid_frames < TEMP_CALIB_NUM_FRAMES) {
            // 本轮尝试失败，进入重试逻辑
            calib_retry_count++;
            if (calib_retry_count >= TEMP_CALIB_MAX_RETRIES) {
                g_state = TEMP_CALIB_FAILED;
                // 如果 NVS 有旧校准值，降级使用
                if (g_calib.valid) {
                    Serial.printf("[%s] 校准失败（%d 次重试），降级使用 NVS 旧校准值\n",
                                  TAG, TEMP_CALIB_MAX_RETRIES);
                } else {
                    Serial.printf("[%s] 校准失败（%d 次重试），使用默认校准值\n",
                                  TAG, TEMP_CALIB_MAX_RETRIES);
                }
                return;
            }

            // 重置帧累积，等待下次重试
            calib_sum_x = 0.0f;
            calib_sum_y = 0.0f;
            calib_sum_z = 0.0f;
            calib_sum_temp = 0.0f;
            calib_valid_frames = 0;
            calib_total_frames = 0;
            calib_retry_time = millis();

            Serial.printf("[%s] 校准帧全被振动污染，重试 %d/%d（等待 %d ms）\n",
                          TAG, calib_retry_count, TEMP_CALIB_MAX_RETRIES,
                          TEMP_CALIB_RETRY_DELAY_MS);
        }
        return;
    }

    // 重试间隔等待：如果 retry_time 非零，检查是否到达重试时间
    if (calib_retry_time > 0) {
        if (millis() - calib_retry_time < TEMP_CALIB_RETRY_DELAY_MS) {
            return;  // 还在等待重试间隔
        }
        calib_retry_time = 0;  // 间隔已过，继续采集
        Serial.printf("[%s] 重试 %d/%d 开始采集\n",
                      TAG, calib_retry_count, TEMP_CALIB_MAX_RETRIES);
    }

    // 累积有效帧
    calib_sum_x += ax;
    calib_sum_y += ay;
    calib_sum_z += az;
    calib_sum_temp += temperature;
    calib_valid_frames++;

    if (calib_valid_frames % 10 == 0) {
        Serial.printf("[%s] 校准进度: %d/%d 有效帧 (已检查 %d 帧)\n",
                      TAG, calib_valid_frames, TEMP_CALIB_NUM_FRAMES,
                      calib_total_frames);
    }

    // 检查是否达到目标帧数
    if (calib_valid_frames >= TEMP_CALIB_NUM_FRAMES) {
        // 计算均值作为基础零偏
        g_calib.bias_base_x = calib_sum_x / (float)calib_valid_frames;
        g_calib.bias_base_y = calib_sum_y / (float)calib_valid_frames;
        g_calib.bias_base_z = calib_sum_z / (float)calib_valid_frames;
        g_calib.T_ref = calib_sum_temp / (float)calib_valid_frames;
        g_calib.valid = 1;
        g_calib.learn_count = 0;

        // 保留 k1/k2 初始值（来自 NVS 旧值或默认值）
        // 如果 NVS 无旧值，使用默认值
        if (g_calib.k1_x == 0.0f && g_calib.k1_y == 0.0f && g_calib.k1_z == 0.0f) {
            g_calib.k1_x = TEMP_CALIB_DEFAULT_K1;
            g_calib.k1_y = TEMP_CALIB_DEFAULT_K1;
            g_calib.k1_z = TEMP_CALIB_DEFAULT_K1;
        }

        // 持久化
        calib_persist();

        g_state = TEMP_CALIB_DONE;
        Serial.printf("[%s] 校准完成! bias=[%.5f, %.5f, %.5f] g, T_ref=%.1f°C, k1=[%.5f, %.5f, %.5f]\n",
                      TAG,
                      g_calib.bias_base_x, g_calib.bias_base_y, g_calib.bias_base_z,
                      g_calib.T_ref,
                      g_calib.k1_x, g_calib.k1_y, g_calib.k1_z);
    }
}

TempCalibState temp_calib_get_state(void) {
    return g_state;
}

float temp_calib_get_x_bias(float temperature) {
    if (!g_calib.valid) return 0.0f;
    return compute_bias(g_calib.bias_base_x, g_calib.k1_x, g_calib.k2_x,
                        g_calib.T_ref, temperature);
}

float temp_calib_get_y_bias(float temperature) {
    if (!g_calib.valid) return 0.0f;
    return compute_bias(g_calib.bias_base_y, g_calib.k1_y, g_calib.k2_y,
                        g_calib.T_ref, temperature);
}

float temp_calib_get_z_bias(float temperature) {
    if (!g_calib.valid) return 0.0f;
    return compute_bias(g_calib.bias_base_z, g_calib.k1_z, g_calib.k2_z,
                        g_calib.T_ref, temperature);
}

void temp_calib_learn(float observed_mean_x, float observed_mean_y,
                       float observed_mean_z,
                       float temperature, uint8_t alarm_status) {
    // 校准数据无效时不学习
    if (!g_calib.valid) return;

    // 仅在正常状态下学习
    if (alarm_status != 0x00) return;

    // 温度无效时不学习
    if (temperature == 0.0f || isnan(temperature)) return;

    // 温差太小会导致 k1 更新不稳定（除以接近零的数）
    float dT = temperature - g_calib.T_ref;
    if (fabsf(dT) < 0.5f) return;  // 温差 < 0.5°C 时不更新

    // 计算理论零偏
    float bias_th_x = compute_bias(g_calib.bias_base_x, g_calib.k1_x, g_calib.k2_x,
                                    g_calib.T_ref, temperature);
    float bias_th_y = compute_bias(g_calib.bias_base_y, g_calib.k1_y, g_calib.k2_y,
                                    g_calib.T_ref, temperature);
    float bias_th_z = compute_bias(g_calib.bias_base_z, g_calib.k1_z, g_calib.k2_z,
                                    g_calib.T_ref, temperature);

    // 计算残余零偏
    float residual_x = observed_mean_x - bias_th_x;
    float residual_y = observed_mean_y - bias_th_y;
    float residual_z = observed_mean_z - bias_th_z;

    // EMA 更新 k1（仅更新一阶系数，二阶暂不学习）
    float update_x = TEMP_CALIB_LEARN_ALPHA * residual_x / dT;
    float update_y = TEMP_CALIB_LEARN_ALPHA * residual_y / dT;
    float update_z = TEMP_CALIB_LEARN_ALPHA * residual_z / dT;

    // 更新量限幅：单次更新不超过 0.001 g/°C（防止异常值污染）
    float max_update = 0.001f;
    if (fabsf(update_x) > max_update) update_x = copysignf(max_update, update_x);
    if (fabsf(update_y) > max_update) update_y = copysignf(max_update, update_y);
    if (fabsf(update_z) > max_update) update_z = copysignf(max_update, update_z);

    g_calib.k1_x += update_x;
    g_calib.k1_y += update_y;
    g_calib.k1_z += update_z;

    // k1 范围保护：限制在 [-0.05, 0.05] g/°C
    if (g_calib.k1_x < -0.05f) g_calib.k1_x = -0.05f;
    if (g_calib.k1_x >  0.05f) g_calib.k1_x =  0.05f;
    if (g_calib.k1_y < -0.05f) g_calib.k1_y = -0.05f;
    if (g_calib.k1_y >  0.05f) g_calib.k1_y =  0.05f;
    if (g_calib.k1_z < -0.05f) g_calib.k1_z = -0.05f;
    if (g_calib.k1_z >  0.05f) g_calib.k1_z =  0.05f;

    g_calib.learn_count++;

    // 定期持久化
    if (g_calib.learn_count % TEMP_CALIB_PERSIST_INTERVAL == 0) {
        calib_persist();
        Serial.printf("[%s] 在线学习: k1=[%.5f, %.5f, %.5f] dT=%.1f°C learn=%d (已持久化)\n",
                      TAG, g_calib.k1_x, g_calib.k1_y, g_calib.k1_z,
                      dT, g_calib.learn_count);
    }
}

const TempCalibData* temp_calib_get_data(void) {
    return &g_calib;
}

bool temp_calib_is_valid(void) {
    return g_calib.valid != 0;
}

void temp_calib_reset(void) {
    calib_set_defaults(&g_calib);
    calib_persist();

    // 重置运行时状态
    g_state = TEMP_CALIB_IDLE;
    calib_sum_x = 0.0f;
    calib_sum_y = 0.0f;
    calib_sum_z = 0.0f;
    calib_sum_temp = 0.0f;
    calib_valid_frames = 0;
    calib_total_frames = 0;
    calib_retry_count = 0;
    calib_retry_time = 0;

    Serial.printf("[%s] 校准数据已重置\n", TAG);
}

void temp_calib_get_progress(uint16_t *valid_frames, uint16_t *total_frames,
                              uint8_t *retry_count) {
    if (valid_frames) *valid_frames = calib_valid_frames;
    if (total_frames) *total_frames = TEMP_CALIB_NUM_FRAMES;
    if (retry_count) *retry_count = calib_retry_count;
}
