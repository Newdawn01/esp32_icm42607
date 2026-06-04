/**
 * @file output_filter.cpp
 * @brief 输出滤波层实现 — EMA + 中值 + 时间平均 + 报警延迟
 * @version 1.0
 */

#include "output_filter.h"
#include "device_defines.h"
#include <Arduino.h>
#include <string.h>
#include <algorithm>

static const char *TAG = "FILTER";

// 全局滤波状态
static OutputFilterState filter_state;

// =====================================================
// 中值滤波辅助函数
// =====================================================

static float calculate_median(float *window, uint8_t count) {
    if (count == 0) return 0.0f;
    if (count == 1) return window[0];
    
    // 复制数据到临时数组进行排序
    float temp[OUTPUT_FILTER_MEDIAN_WINDOW];
    memcpy(temp, window, count * sizeof(float));
    
    // 简单的冒泡排序（窗口小，性能影响可忽略）
    for (uint8_t i = 0; i < count - 1; i++) {
        for (uint8_t j = 0; j < count - i - 1; j++) {
            if (temp[j] > temp[j + 1]) {
                float swap = temp[j];
                temp[j] = temp[j + 1];
                temp[j + 1] = swap;
            }
        }
    }
    
    // 返回中值
    if (count % 2 == 0) {
        return (temp[count / 2 - 1] + temp[count / 2]) * 0.5f;
    } else {
        return temp[count / 2];
    }
}

// =====================================================
// 报警判断函数
// =====================================================

static uint8_t evaluate_alarm(float max_velocity, float max_kurtosis,
                              float velocity_threshold, float kurtosis_threshold) {
    // 速度取绝对值（速度 RMS 本身非负，但防御性编程）
    float vel = fabsf(max_velocity);
    float kurt = max_kurtosis;
    if (kurt < 1.0f) kurt = 3.0f;  // 异常值保护

    bool velocity_alarm = (vel > velocity_threshold);
    bool kurtosis_alarm = (kurt > kurtosis_threshold);

    if (velocity_alarm && kurtosis_alarm) {
        return ALARM_STATUS_CRITICAL;
    } else if (velocity_alarm) {
        return ALARM_STATUS_RMS_WARN;
    } else if (kurtosis_alarm) {
        return ALARM_STATUS_KURT_WARN;
    } else {
        return ALARM_STATUS_NORMAL;
    }
}

// =====================================================
// 初始化
// =====================================================

void output_filter_init(void) {
    memset(&filter_state, 0, sizeof(OutputFilterState));
    filter_state.ema_initialized = false;
    filter_state.median_count = 0;
    filter_state.median_index = 0;
    filter_state.time_avg_sum_velocity = 0.0f;
    filter_state.time_avg_count = 0;
    filter_state.time_avg_last_update = millis();
    filter_state.alarm_delay_count = 0;
    filter_state.last_alarm_status = ALARM_STATUS_NORMAL;
    
    Serial.printf("[%s] 输出滤波器初始化完成\n", TAG);
}

// =====================================================
// EMA 平滑
// =====================================================

static void ema_update(float *ema_value, float new_value) {
    if (!filter_state.ema_initialized) {
        *ema_value = new_value;
    } else {
        *ema_value = OUTPUT_FILTER_EMA_ALPHA * new_value + 
                     (1.0f - OUTPUT_FILTER_EMA_ALPHA) * (*ema_value);
    }
}

// =====================================================
// ISO 10816 时间平均
// =====================================================

static float time_average_update(float velocity_rms) {
    uint32_t now = millis();
    
    // 每秒更新一次时间平均
    if (now - filter_state.time_avg_last_update >= 1000) {
        // 重置时间平均窗口
        filter_state.time_avg_sum_velocity = 0.0f;
        filter_state.time_avg_count = 0;
        filter_state.time_avg_last_update = now;
    }
    
    // 累加速度 RMS
    filter_state.time_avg_sum_velocity += velocity_rms;
    filter_state.time_avg_count++;
    
    // 返回时间平均值
    if (filter_state.time_avg_count > 0) {
        return filter_state.time_avg_sum_velocity / (float)filter_state.time_avg_count;
    } else {
        return velocity_rms;
    }
}

// =====================================================
// 报警延迟
// =====================================================

static uint8_t alarm_delay_process(uint8_t current_alarm) {
    if (current_alarm != ALARM_STATUS_NORMAL) {
        // 当前有报警
        if (current_alarm == filter_state.last_alarm_status) {
            // 连续相同报警
            if (filter_state.alarm_delay_count < OUTPUT_FILTER_ALARM_DELAY) {
                filter_state.alarm_delay_count++;
            }
        } else {
            // 不同报警，重置计数
            filter_state.alarm_delay_count = 1;
            filter_state.last_alarm_status = current_alarm;
        }
        
        // 达到延迟阈值才真正报警
        if (filter_state.alarm_delay_count >= OUTPUT_FILTER_ALARM_DELAY) {
            return current_alarm;
        } else {
            return ALARM_STATUS_NORMAL;
        }
    } else {
        // 当前无报警，重置状态
        filter_state.alarm_delay_count = 0;
        filter_state.last_alarm_status = ALARM_STATUS_NORMAL;
        return ALARM_STATUS_NORMAL;
    }
}

// =====================================================
// 主处理函数
// =====================================================

uint8_t output_filter_process(
    float input_x_velocity, float input_y_velocity, float input_z_velocity,
    float input_x_kurtosis, float input_y_kurtosis, float input_z_kurtosis,
    float input_x_accel_peak, float input_y_accel_peak, float input_z_accel_peak,
    float input_x_disp_p2p, float input_y_disp_p2p, float input_z_disp_p2p,
    float *output_x_velocity, float *output_y_velocity, float *output_z_velocity,
    float *output_x_kurtosis, float *output_y_kurtosis, float *output_z_kurtosis,
    float *output_x_accel_peak, float *output_y_accel_peak, float *output_z_accel_peak,
    float *output_x_disp_p2p, float *output_y_disp_p2p, float *output_z_disp_p2p,
    float velocity_threshold, float kurtosis_threshold
) {
    // 1. EMA 平滑
    ema_update(&filter_state.ema_velocity_x, input_x_velocity);
    ema_update(&filter_state.ema_velocity_y, input_y_velocity);
    ema_update(&filter_state.ema_velocity_z, input_z_velocity);
    ema_update(&filter_state.ema_kurtosis_x, input_x_kurtosis);
    ema_update(&filter_state.ema_kurtosis_y, input_y_kurtosis);
    ema_update(&filter_state.ema_kurtosis_z, input_z_kurtosis);
    ema_update(&filter_state.ema_accel_peak_x, input_x_accel_peak);
    ema_update(&filter_state.ema_accel_peak_y, input_y_accel_peak);
    ema_update(&filter_state.ema_accel_peak_z, input_z_accel_peak);
    ema_update(&filter_state.ema_disp_p2p_x, input_x_disp_p2p);
    ema_update(&filter_state.ema_disp_p2p_y, input_y_disp_p2p);
    ema_update(&filter_state.ema_disp_p2p_z, input_z_disp_p2p);
    
    if (!filter_state.ema_initialized) {
        filter_state.ema_initialized = true;
    }
    
    // 2. 中值滤波 — 所有窗口共用同一个写入槽位（每帧推进一次）
    uint8_t slot = filter_state.median_index;
    filter_state.median_window_velocity_x[slot] = filter_state.ema_velocity_x;
    filter_state.median_window_velocity_y[slot] = filter_state.ema_velocity_y;
    filter_state.median_window_velocity_z[slot] = filter_state.ema_velocity_z;
    filter_state.median_window_kurtosis_x[slot] = filter_state.ema_kurtosis_x;
    filter_state.median_window_kurtosis_y[slot] = filter_state.ema_kurtosis_y;
    filter_state.median_window_kurtosis_z[slot] = filter_state.ema_kurtosis_z;
    filter_state.median_window_accel_peak_x[slot] = filter_state.ema_accel_peak_x;
    filter_state.median_window_accel_peak_y[slot] = filter_state.ema_accel_peak_y;
    filter_state.median_window_accel_peak_z[slot] = filter_state.ema_accel_peak_z;
    filter_state.median_window_disp_p2p_x[slot] = filter_state.ema_disp_p2p_x;
    filter_state.median_window_disp_p2p_y[slot] = filter_state.ema_disp_p2p_y;
    filter_state.median_window_disp_p2p_z[slot] = filter_state.ema_disp_p2p_z;
    // 推进槽位
    filter_state.median_index = (slot + 1) % OUTPUT_FILTER_MEDIAN_WINDOW;
    if (filter_state.median_count < OUTPUT_FILTER_MEDIAN_WINDOW) {
        filter_state.median_count++;
    }
    
    // 计算中值
    *output_x_velocity = calculate_median(filter_state.median_window_velocity_x, filter_state.median_count);
    *output_y_velocity = calculate_median(filter_state.median_window_velocity_y, filter_state.median_count);
    *output_z_velocity = calculate_median(filter_state.median_window_velocity_z, filter_state.median_count);
    *output_x_kurtosis = calculate_median(filter_state.median_window_kurtosis_x, filter_state.median_count);
    *output_y_kurtosis = calculate_median(filter_state.median_window_kurtosis_y, filter_state.median_count);
    *output_z_kurtosis = calculate_median(filter_state.median_window_kurtosis_z, filter_state.median_count);
    *output_x_accel_peak = calculate_median(filter_state.median_window_accel_peak_x, filter_state.median_count);
    *output_y_accel_peak = calculate_median(filter_state.median_window_accel_peak_y, filter_state.median_count);
    *output_z_accel_peak = calculate_median(filter_state.median_window_accel_peak_z, filter_state.median_count);
    *output_x_disp_p2p = calculate_median(filter_state.median_window_disp_p2p_x, filter_state.median_count);
    *output_y_disp_p2p = calculate_median(filter_state.median_window_disp_p2p_y, filter_state.median_count);
    *output_z_disp_p2p = calculate_median(filter_state.median_window_disp_p2p_z, filter_state.median_count);
    
    // 3. ISO 10816 时间平均（只对速度 RMS 做时间平均）
    *output_x_velocity = time_average_update(*output_x_velocity);
    *output_y_velocity = time_average_update(*output_y_velocity);
    *output_z_velocity = time_average_update(*output_z_velocity);
    
    // 4. 报警延迟（基于滤波后的速度）
    float filtered_max_velocity = fmaxf(fmaxf(fabsf(*output_x_velocity), fabsf(*output_y_velocity)), fabsf(*output_z_velocity));
    float max_kurtosis = fmaxf(fmaxf(*output_x_kurtosis, *output_y_kurtosis), *output_z_kurtosis);
    uint8_t current_alarm = evaluate_alarm(filtered_max_velocity, max_kurtosis, velocity_threshold, kurtosis_threshold);
    uint8_t filtered_alarm = alarm_delay_process(current_alarm);
    
    Serial.printf("[%s] 滤波: V=%.2f/%.2f/%.2f K=%.2f/%.2f/%.2f Ap=%.3f/%.3f/%.3f Dp=%.1f/%.1f/%.1f\n",
                  TAG, *output_x_velocity, *output_y_velocity, *output_z_velocity,
                  *output_x_kurtosis, *output_y_kurtosis, *output_z_kurtosis,
                  *output_x_accel_peak, *output_y_accel_peak, *output_z_accel_peak,
                  *output_x_disp_p2p, *output_y_disp_p2p, *output_z_disp_p2p);
    
    return filtered_alarm;
}

// =====================================================
// 获取滤波状态
// =====================================================

const OutputFilterState* output_filter_get_state(void) {
    return &filter_state;
}

// =====================================================
// 重置滤波器
// =====================================================

void output_filter_reset(void) {
    output_filter_init();
}
