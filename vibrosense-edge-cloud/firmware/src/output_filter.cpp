/**
 * @file output_filter.cpp
 * @brief 输出滤波层实现 — EMA + 中值 + 报警延迟
 * @version 1.1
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

static void fill_median_window(float *window, float value) {
    for (uint8_t i = 0; i < OUTPUT_FILTER_MEDIAN_WINDOW; i++) {
        window[i] = value;
    }
}

// A periodic measurement can outlive an earlier vibration event by several
// minutes. Re-seed the median history when it is clearly stale relative to
// the current EMA state; otherwise an old high value can be reported again
// while the current DSP input is already small.
static bool median_history_is_stale(float median_value, float ema_value) {
    const float tolerance = fmaxf(0.75f, fabsf(ema_value) * 2.5f);
    return fabsf(median_value - ema_value) > tolerance;
}

static void reseed_median_history(void) {
    fill_median_window(filter_state.median_window_velocity_x, filter_state.ema_velocity_x);
    fill_median_window(filter_state.median_window_velocity_y, filter_state.ema_velocity_y);
    fill_median_window(filter_state.median_window_velocity_z, filter_state.ema_velocity_z);
    fill_median_window(filter_state.median_window_kurtosis_x, filter_state.ema_kurtosis_x);
    fill_median_window(filter_state.median_window_kurtosis_y, filter_state.ema_kurtosis_y);
    fill_median_window(filter_state.median_window_kurtosis_z, filter_state.ema_kurtosis_z);
    fill_median_window(filter_state.median_window_accel_peak_x, filter_state.ema_accel_peak_x);
    fill_median_window(filter_state.median_window_accel_peak_y, filter_state.ema_accel_peak_y);
    fill_median_window(filter_state.median_window_accel_peak_z, filter_state.ema_accel_peak_z);
    fill_median_window(filter_state.median_window_disp_p2p_x, filter_state.ema_disp_p2p_x);
    fill_median_window(filter_state.median_window_disp_p2p_y, filter_state.ema_disp_p2p_y);
    fill_median_window(filter_state.median_window_disp_p2p_z, filter_state.ema_disp_p2p_z);
    filter_state.median_count = 1;
    filter_state.median_index = 1 % OUTPUT_FILTER_MEDIAN_WINDOW;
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

    const bool stale_history =
        median_history_is_stale(
            calculate_median(filter_state.median_window_velocity_x, filter_state.median_count),
            filter_state.ema_velocity_x) ||
        median_history_is_stale(
            calculate_median(filter_state.median_window_velocity_y, filter_state.median_count),
            filter_state.ema_velocity_y) ||
        median_history_is_stale(
            calculate_median(filter_state.median_window_velocity_z, filter_state.median_count),
            filter_state.ema_velocity_z);

    if (stale_history && filter_state.median_count > 1) {
        reseed_median_history();
        Serial.printf("[%s] 检测到过期历史窗口，已按当前 EMA 重播种\n", TAG);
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
    
    // 3. 报警延迟基于当前原始 DSP 特征，避免显示滤波器掩盖真实异常。
    float raw_max_velocity = fmaxf(fmaxf(fabsf(input_x_velocity), fabsf(input_y_velocity)), fabsf(input_z_velocity));
    float raw_max_kurtosis = fmaxf(fmaxf(input_x_kurtosis, input_y_kurtosis), input_z_kurtosis);
    uint8_t current_alarm = evaluate_alarm(raw_max_velocity, raw_max_kurtosis,
                                           velocity_threshold, kurtosis_threshold);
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
