/**
 * @file dsp_engine.cpp
 * @brief 数字信号处理引擎实现
 * @version 4.1 — 修复Z轴数据异常：HPF前预减均值消除重力阶跃瞬态
 *
 * v4.0: 二阶 Butterworth HPF + 速度后滤波 + 数值稳定性
 * v4.1: 增加 remove_mean 预处理，解决 Z 轴重力 DC 导致 HPF 阶跃响应过长问题
 */

#include "dsp_engine.h"
#include <Arduino.h>
#include <math.h>
#include <string.h>

static const char *TAG = "DSP";

// =====================================================
// 二阶 Butterworth 高通滤波器 (Biquad Direct Form I)
// =====================================================

typedef struct {
    float b0, b1, b2, a1, a2;  // 归一化系数
    float x1, x2, y1, y2;      // 状态变量
} BiquadHPF;

static void biquad_init(BiquadHPF *f, float fc, float fs) {
    float w0 = 2.0f * (float)M_PI * fc / fs;
    float sin_w0 = sinf(w0);
    float cos_w0 = cosf(w0);
    float alpha = sin_w0 / (2.0f * 0.7071f);  // Q = 0.707 (Butterworth)

    float a0_inv = 1.0f / (1.0f + alpha);
    f->b0 = (1.0f + cos_w0) * 0.5f * a0_inv;
    f->b1 = -(1.0f + cos_w0) * a0_inv;
    f->b2 = f->b0;
    f->a1 = -2.0f * cos_w0 * a0_inv;
    f->a2 = (1.0f - alpha) * a0_inv;

    f->x1 = f->x2 = f->y1 = f->y2 = 0.0f;
}

static inline float biquad_process(BiquadHPF *f, float x) {
    float y = f->b0 * x + f->b1 * f->x1 + f->b2 * f->x2
            - f->a1 * f->y1 - f->a2 * f->y2;
    f->x2 = f->x1;
    f->x1 = x;
    f->y2 = f->y1;
    f->y1 = y;
    return y;
}

// =====================================================
// 均值去除（预处理：减少 HPF 阶跃瞬态）
// 在 HPF 之前调用，去除原始加速度中的重力 DC 分量
// =====================================================

static void remove_mean(float *data, size_t len) {
    if (len == 0) return;
    double sum = 0.0;
    for (size_t i = 0; i < len; i++) sum += (double)data[i];
    float mean = (float)(sum / len);
    for (size_t i = 0; i < len; i++) data[i] -= mean;
}

// =====================================================
// 基础统计函数
// =====================================================

float dsp_calc_rms(const float *data, size_t len) {
    if (len == 0) return 0.0f;

    double sum_sq = 0.0;  // double 精度避免大数组累积误差
    for (size_t i = 0; i < len; i++) {
        sum_sq += (double)data[i] * (double)data[i];
    }
    return (float)sqrt(sum_sq / len);
}

float dsp_calc_kurtosis(const float *data, size_t len) {
    if (len < 4) return 3.0f;

    // Welford 在线算法计算均值和方差（单遍遍历）
    double mean = 0.0;
    double m2 = 0.0;
    for (size_t i = 0; i < len; i++) {
        double delta = (double)data[i] - mean;
        mean += delta / (i + 1);
        double delta2 = (double)data[i] - mean;
        m2 += delta * delta2;
    }
    double var = m2 / len;

    if (var < 1e-20) return 3.0f;  // var² 下溢保护

    // 计算四阶中心矩（用 double 精度）
    double m4 = 0.0;
    for (size_t i = 0; i < len; i++) {
        double diff = (double)data[i] - mean;
        double d2 = diff * diff;
        m4 += d2 * d2;
    }
    m4 /= len;

    float kurtosis = (float)(m4 / (var * var));

    // 异常值保护：峭度理论最小值 ≈ 1（均匀分布），正态 = 3
    if (kurtosis < 1.0f) kurtosis = 3.0f;
    if (kurtosis > 100.0f) kurtosis = 100.0f;  // 防止极端异常值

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
// 二阶高通滤波器（替换原一阶实现）
// =====================================================

void dsp_highpass_filter(float *data, size_t len, float cutoff_hz, float sample_rate) {
    if (len < 2) return;

    BiquadHPF f;
    biquad_init(&f, cutoff_hz, sample_rate);

    for (size_t i = 0; i < len; i++) {
        data[i] = biquad_process(&f, data[i]);
    }
}

// =====================================================
// 积分（含 DC 去除）
// =====================================================

void dsp_integrate_accel_to_velocity(const float *accel, float *velocity, size_t len, float sample_rate) {
    if (len == 0) return;

    // 减去均值去除 DC 分量（重力）
    double mean = 0.0;
    for (size_t i = 0; i < len; i++) mean += accel[i];
    mean /= len;

    float dt = 1.0f / sample_rate;

    // 梯形积分（输入已去 DC）
    velocity[0] = 0.0f;
    for (size_t i = 1; i < len; i++) {
        float a = (float)((double)accel[i] - mean) + (float)((double)accel[i-1] - mean);
        velocity[i] = velocity[i-1] + a * 0.5f * dt;
    }

    // 转换单位: g → mm/s (1 g = 9800 mm/s²)
    for (size_t i = 0; i < len; i++) {
        velocity[i] *= 9800.0f;
    }
}

// =====================================================
// 综合特征计算 (v4.1 — 完整 15 参数边缘端计算 + 重力预补偿)
// =====================================================

void dsp_compute_features(
    const float *accel_x, const float *accel_y, const float *accel_z,
    size_t len, float sample_rate,
    float *x_velocity, float *y_velocity, float *z_velocity,
    float *x_kurtosis, float *y_kurtosis, float *z_kurtosis,
    float *x_accel_peak, float *y_accel_peak, float *z_accel_peak,
    float *x_disp_p2p, float *y_disp_p2p, float *z_disp_p2p
) {
    float *velocity_x = (float *)malloc(len * sizeof(float));
    float *velocity_y = (float *)malloc(len * sizeof(float));
    float *velocity_z = (float *)malloc(len * sizeof(float));
    float *buf = (float *)malloc(len * sizeof(float));  // 复用缓冲区

    if (!velocity_x || !velocity_y || !velocity_z || !buf) {
        Serial.printf("[%s] 内存分配失败!\n", TAG);
        if (velocity_x) free(velocity_x);
        if (velocity_y) free(velocity_y);
        if (velocity_z) free(velocity_z);
        if (buf) free(buf);
        *x_velocity = *y_velocity = *z_velocity = 0.0f;
        *x_kurtosis = *y_kurtosis = *z_kurtosis = 3.0f;
        *x_accel_peak = *y_accel_peak = *z_accel_peak = 0.0f;
        *x_disp_p2p = *y_disp_p2p = *z_disp_p2p = 0.0f;
        return;
    }

    float accel_hp_cutoff = 1.0f;
    float velocity_hp_cutoff = 0.5f;
    float disp_hp_cutoff = 0.3f;  // 位移 HPF: 0.3 Hz（二次积分漂移更严重，用更低截止）

    BiquadHPF vel_hpf_x, vel_hpf_y, vel_hpf_z;
    biquad_init(&vel_hpf_x, velocity_hp_cutoff, sample_rate);
    biquad_init(&vel_hpf_y, velocity_hp_cutoff, sample_rate);
    biquad_init(&vel_hpf_z, velocity_hp_cutoff, sample_rate);

    // === X 轴 ===
    memcpy(buf, accel_x, len * sizeof(float));
    remove_mean(buf, len);  // 预减均值：去除重力 DC 分量，减少 HPF 阶跃瞬态
    dsp_highpass_filter(buf, len, accel_hp_cutoff, sample_rate);
    *x_accel_peak = dsp_calc_peak(buf, len);           // 加速度峰值 (g)
    *x_kurtosis = dsp_calc_kurtosis(buf, len);         // 峭度
    dsp_integrate_accel_to_velocity(buf, velocity_x, len, sample_rate);
    for (size_t i = 0; i < len; i++) velocity_x[i] = biquad_process(&vel_hpf_x, velocity_x[i]);
    *x_velocity = dsp_calc_rms(velocity_x, len);       // 速度 RMS (mm/s)
    // 位移：对速度积分 → HPF 去漂移 → 峰峰值
    dsp_highpass_filter(velocity_x, len, disp_hp_cutoff, sample_rate);
    float dt = 1.0f / sample_rate;
    buf[0] = 0.0f;
    for (size_t i = 1; i < len; i++) {
        buf[i] = buf[i-1] + (velocity_x[i] + velocity_x[i-1]) * 0.5f * dt;
    }
    // 速度 mm/s × 秒 = mm，转 μm
    for (size_t i = 0; i < len; i++) buf[i] *= 1000.0f;
    *x_disp_p2p = dsp_calc_peak_to_peak(buf, len);     // 位移峰峰值 (μm)

    // === Y 轴 ===
    memcpy(buf, accel_y, len * sizeof(float));
    remove_mean(buf, len);  // 预减均值：去除重力 DC 分量，减少 HPF 阶跃瞬态
    dsp_highpass_filter(buf, len, accel_hp_cutoff, sample_rate);
    *y_accel_peak = dsp_calc_peak(buf, len);
    *y_kurtosis = dsp_calc_kurtosis(buf, len);
    dsp_integrate_accel_to_velocity(buf, velocity_y, len, sample_rate);
    for (size_t i = 0; i < len; i++) velocity_y[i] = biquad_process(&vel_hpf_y, velocity_y[i]);
    *y_velocity = dsp_calc_rms(velocity_y, len);
    dsp_highpass_filter(velocity_y, len, disp_hp_cutoff, sample_rate);
    buf[0] = 0.0f;
    for (size_t i = 1; i < len; i++) {
        buf[i] = buf[i-1] + (velocity_y[i] + velocity_y[i-1]) * 0.5f * dt;
    }
    for (size_t i = 0; i < len; i++) buf[i] *= 1000.0f;
    *y_disp_p2p = dsp_calc_peak_to_peak(buf, len);

    // === Z 轴 ===
    memcpy(buf, accel_z, len * sizeof(float));
    remove_mean(buf, len);  // 预减均值：去除重力 DC 分量，减少 HPF 阶跃瞬态（关键修复：Z轴受1g重力影响最大）
    dsp_highpass_filter(buf, len, accel_hp_cutoff, sample_rate);
    *z_accel_peak = dsp_calc_peak(buf, len);
    *z_kurtosis = dsp_calc_kurtosis(buf, len);
    dsp_integrate_accel_to_velocity(buf, velocity_z, len, sample_rate);
    for (size_t i = 0; i < len; i++) velocity_z[i] = biquad_process(&vel_hpf_z, velocity_z[i]);
    *z_velocity = dsp_calc_rms(velocity_z, len);
    dsp_highpass_filter(velocity_z, len, disp_hp_cutoff, sample_rate);
    buf[0] = 0.0f;
    for (size_t i = 1; i < len; i++) {
        buf[i] = buf[i-1] + (velocity_z[i] + velocity_z[i-1]) * 0.5f * dt;
    }
    for (size_t i = 0; i < len; i++) buf[i] *= 1000.0f;
    *z_disp_p2p = dsp_calc_peak_to_peak(buf, len);

    free(velocity_x);
    free(velocity_y);
    free(velocity_z);
    free(buf);

    Serial.printf("[%s] v4.1: V=%.2f/%.2f/%.2f Ap=%.3f/%.3f/%.3f Dp=%.1f/%.1f/%.1f K=%.2f/%.2f/%.2f\n",
                  TAG, *x_velocity, *y_velocity, *z_velocity,
                  *x_accel_peak, *y_accel_peak, *z_accel_peak,
                  *x_disp_p2p, *y_disp_p2p, *z_disp_p2p,
                  *x_kurtosis, *y_kurtosis, *z_kurtosis);
}

// =====================================================
// 报警判断（修复峭度比较逻辑）
// =====================================================

uint8_t dsp_evaluate_alarm(
    float x_velocity, float y_velocity, float z_velocity,
    float x_kurtosis, float y_kurtosis, float z_kurtosis,
    float velocity_threshold, float kurtosis_threshold
) {
    // 速度取绝对值（速度 RMS 本身非负，但防御性编程）
    float max_velocity = fmaxf(fmaxf(fabsf(x_velocity), fabsf(y_velocity)), fabsf(z_velocity));

    // 峭度直接比较原值（不取 fabsf，峭度理论 ≥ 1）
    float max_kurtosis = fmaxf(fmaxf(x_kurtosis, y_kurtosis), z_kurtosis);
    if (max_kurtosis < 1.0f) max_kurtosis = 3.0f;  // 异常值保护

    bool velocity_alarm = (max_velocity > velocity_threshold);
    bool kurtosis_alarm = (max_kurtosis > kurtosis_threshold);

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
