/**
 * @file dsp_engine.cpp
 * @brief 数字信号处理引擎实现
 * @version 2.1 — 修复 Z 轴重力 DC 残余导致速度飙升
 */

#include "dsp_engine.h"
#include <Arduino.h>
#include <math.h>
#include <string.h>

static const char *TAG = "DSP";

// =====================================================
// 基础统计函数
// =====================================================

float dsp_calc_rms(const float *data, size_t len) {
    if (len == 0) return 0.0f;

    float sum_sq = 0.0f;
    for (size_t i = 0; i < len; i++) {
        sum_sq += data[i] * data[i];
    }
    return sqrtf(sum_sq / len);
}

float dsp_calc_kurtosis(const float *data, size_t len) {
    if (len < 4) return 3.0f;  // 样本太少，返回正态分布的峭度

    // 计算均值
    float mean = 0.0f;
    for (size_t i = 0; i < len; i++) {
        mean += data[i];
    }
    mean /= len;

    // 计算标准差
    float var = 0.0f;
    for (size_t i = 0; i < len; i++) {
        float diff = data[i] - mean;
        var += diff * diff;
    }
    var /= len;
    float std_dev = sqrtf(var);

    if (std_dev < 1e-10f) return 3.0f;  // 避免除零

    // 计算四阶中心矩
    float m4 = 0.0f;
    for (size_t i = 0; i < len; i++) {
        float diff = data[i] - mean;
        m4 += diff * diff * diff * diff;
    }
    m4 /= len;

    // 峭度 = m4 / σ^4
    float kurtosis = m4 / (var * var);

    return kurtosis;
}

float dsp_calc_peak(const float *data, size_t len) {
    if (len == 0) return 0.0f;

    float max_val = fabsf(data[0]);
    for (size_t i = 1; i < len; i++) {
        float abs_val = fabsf(data[i]);
        if (abs_val > max_val) {
            max_val = abs_val;
        }
    }
    return max_val;
}

float dsp_calc_peak_to_peak(const float *data, size_t len) {
    if (len == 0) return 0.0f;

    float min_val = data[0];
    float max_val = data[0];

    for (size_t i = 1; i < len; i++) {
        if (data[i] < min_val) min_val = data[i];
        if (data[i] > max_val) max_val = data[i];
    }

    return max_val - min_val;
}

// =====================================================
// 滤波器
// =====================================================

void dsp_highpass_filter(float *data, size_t len, float cutoff_hz, float sample_rate) {
    if (len < 2) return;

    // 一阶高通滤波器
    // y[n] = α * (y[n-1] + x[n] - x[n-1])
    // α = RC / (RC + dt) = 1 / (1 + 2πf*dt)

    float dt = 1.0f / sample_rate;
    float rc = 1.0f / (2.0f * 3.14159265f * cutoff_hz);
    float alpha = rc / (rc + dt);

    float prev_input = data[0];
    float prev_output = 0.0f;

    for (size_t i = 0; i < len; i++) {
        float input = data[i];
        float output = alpha * (prev_output + input - prev_input);
        data[i] = output;
        prev_input = input;
        prev_output = output;
    }
}

// =====================================================
// 积分（含 DC 去除）
// =====================================================

void dsp_integrate_accel_to_velocity(const float *accel, float *velocity, size_t len, float sample_rate) {
    if (len == 0) return;

    // 先减去均值，彻底去除 DC 分量（重力）
    float mean = 0.0f;
    for (size_t i = 0; i < len; i++) mean += accel[i];
    mean /= len;

    float dt = 1.0f / sample_rate;

    // 梯形积分（输入已去 DC）
    velocity[0] = 0.0f;
    for (size_t i = 1; i < len; i++) {
        float a = (accel[i] - mean) + (accel[i-1] - mean);
        velocity[i] = velocity[i-1] + a * 0.5f * dt;
    }

    // 转换单位: g → mm/s
    // 1 g = 9.8 m/s² = 9800 mm/s²
    for (size_t i = 0; i < len; i++) {
        velocity[i] *= 9800.0f;
    }
}

// =====================================================
// 综合特征计算
// =====================================================

void dsp_compute_features(
    const float *accel_x, const float *accel_y, const float *accel_z,
    size_t len, float sample_rate,
    float *x_velocity, float *y_velocity, float *z_velocity,
    float *x_kurtosis, float *y_kurtosis, float *z_kurtosis
) {
    // 分配临时缓冲区
    float *velocity_x = (float *)malloc(len * sizeof(float));
    float *velocity_y = (float *)malloc(len * sizeof(float));
    float *velocity_z = (float *)malloc(len * sizeof(float));
    float *accel_filtered = (float *)malloc(len * sizeof(float));

    if (!velocity_x || !velocity_y || !velocity_z || !accel_filtered) {
        Serial.printf("[%s] 内存分配失败!\n", TAG);
        *x_velocity = *y_velocity = *z_velocity = 0.0f;
        *x_kurtosis = *y_kurtosis = *z_kurtosis = 3.0f;
        return;
    }

    // 高通滤波截止频率（去除直流分量和低频漂移）
    float cutoff_hz = 1.0f;  // 1 Hz

    // 处理 X 轴
    memcpy(accel_filtered, accel_x, len * sizeof(float));
    dsp_highpass_filter(accel_filtered, len, cutoff_hz, sample_rate);
    dsp_integrate_accel_to_velocity(accel_filtered, velocity_x, len, sample_rate);
    *x_velocity = dsp_calc_rms(velocity_x, len);
    *x_kurtosis = dsp_calc_kurtosis(accel_filtered, len);

    // 处理 Y 轴
    memcpy(accel_filtered, accel_y, len * sizeof(float));
    dsp_highpass_filter(accel_filtered, len, cutoff_hz, sample_rate);
    dsp_integrate_accel_to_velocity(accel_filtered, velocity_y, len, sample_rate);
    *y_velocity = dsp_calc_rms(velocity_y, len);
    *y_kurtosis = dsp_calc_kurtosis(accel_filtered, len);

    // 处理 Z 轴
    memcpy(accel_filtered, accel_z, len * sizeof(float));
    dsp_highpass_filter(accel_filtered, len, cutoff_hz, sample_rate);
    dsp_integrate_accel_to_velocity(accel_filtered, velocity_z, len, sample_rate);
    *z_velocity = dsp_calc_rms(velocity_z, len);
    *z_kurtosis = dsp_calc_kurtosis(accel_filtered, len);

    // 释放内存
    free(velocity_x);
    free(velocity_y);
    free(velocity_z);
    free(accel_filtered);

    Serial.printf("[%s] 特征计算完成: Vx=%.2f, Vy=%.2f, Vz=%.2f mm/s | Kx=%.2f, Ky=%.2f, Kz=%.2f\n",
                  TAG, *x_velocity, *y_velocity, *z_velocity,
                  *x_kurtosis, *y_kurtosis, *z_kurtosis);
}

// =====================================================
// 报警判断
// =====================================================

uint8_t dsp_evaluate_alarm(
    float x_velocity, float y_velocity, float z_velocity,
    float x_kurtosis, float y_kurtosis, float z_kurtosis,
    float velocity_threshold, float kurtosis_threshold
) {
    // 找出三轴中的最大值
    float max_velocity = fmaxf(fmaxf(fabsf(x_velocity), fabsf(y_velocity)), fabsf(z_velocity));
    float max_kurtosis = fmaxf(fmaxf(fabsf(x_kurtosis), fabsf(y_kurtosis)), fabsf(z_kurtosis));

    bool velocity_alarm = (max_velocity > velocity_threshold);
    bool kurtosis_alarm = (max_kurtosis > kurtosis_threshold);

    if (velocity_alarm && kurtosis_alarm) {
        return ALARM_STATUS_CRITICAL;  // 双超标
    } else if (velocity_alarm) {
        return ALARM_STATUS_RMS_WARN;  // 速度超标
    } else if (kurtosis_alarm) {
        return ALARM_STATUS_KURT_WARN; // 峭度超标
    } else {
        return ALARM_STATUS_NORMAL;    // 正常
    }
}
