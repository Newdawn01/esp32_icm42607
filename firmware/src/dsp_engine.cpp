/**
 * @file dsp_engine.cpp
 * @brief 数字信号处理引擎实现
 * @version 5.1 — DSP集成温漂补偿 + 3σ离群值剔除 + 窗口启动暂态抑制
 *
 * v4.0: 二阶 Butterworth HPF + 速度后滤波 + 数值稳定性
 * v4.1: 增加 remove_mean 预处理，解决 Z 轴重力 DC 导致 HPF 阶跃响应过长问题
 * v5.0: 集成温度漂移补偿 + 3σ离群值剔除（保护积分不发散）
 * v5.1: 跳过每帧滤波/积分启动暂态，减少静止 RMS 漂移
 */

#include "dsp_engine.h"
#include "temp_calib_manager.h"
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
// 3σ 离群值剔除（保护积分不发散）
// 在温补之后、remove_mean 之前调用
// =====================================================

static void reject_outliers_3sigma(float *data, size_t len) {
    if (len < 10) return;  // 数据太少，不做剔除

    // 计算均值和标准差
    double sum = 0.0, sum_sq = 0.0;
    for (size_t i = 0; i < len; i++) {
        sum += (double)data[i];
        sum_sq += (double)data[i] * (double)data[i];
    }
    double mean = sum / (double)len;
    double variance = sum_sq / (double)len - mean * mean;
    if (variance < 0.0) variance = 0.0;
    float std = (float)sqrt(variance);

    if (std < 1e-6f) return;  // 数据几乎无变化，不做剔除

    // 检测离群点并用线性插值替换
    size_t outlier_count = 0;
    float threshold = 3.0f * std;

    for (size_t i = 0; i < len; i++) {
        if (fabsf(data[i] - (float)mean) > threshold) {
            outlier_count++;
            // 线性插值：用前后非离群点的平均值替换
            float prev_val = (i > 0) ? data[i - 1] : data[i + 1];
            float next_val = (i < len - 1) ? data[i + 1] : data[i - 1];
            data[i] = (prev_val + next_val) * 0.5f;
        }
    }

    // 安全检查：如果离群点比例 > 20%，可能是真实冲击信号，打印警告
    if (outlier_count > len / 5) {
        Serial.printf("[DSP] 警告: 3σ剔除替换了 %d/%d 个采样点 (%.1f%%)，可能是真实冲击\n",
                      (int)outlier_count, (int)len, 100.0f * outlier_count / len);
    }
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

// Each 2-second frame starts its biquad and integration state from zero.
// Ignore the first 0.5 s (or 25% of a shorter frame) when calculating
// vibration features so filter start-up transients do not become RMS.
static size_t dsp_settle_samples(size_t len, float sample_rate) {
    if (len < 16 || sample_rate <= 0.0f) return 0;

    size_t quarter_frame = len / 4;
    size_t half_second = (size_t)(sample_rate * 0.5f);
    if (half_second == 0) half_second = 1;
    return quarter_frame < half_second ? quarter_frame : half_second;
}

static float dsp_calc_settled_rms(const float *data, size_t len, size_t settle) {
    if (settle >= len) return dsp_calc_rms(data, len);
    return dsp_calc_rms(data + settle, len - settle);
}

static float dsp_calc_settled_peak(const float *data, size_t len, size_t settle) {
    if (settle >= len) return dsp_calc_peak(data, len);
    return dsp_calc_peak(data + settle, len - settle);
}

static float dsp_calc_settled_peak_to_peak(const float *data, size_t len, size_t settle) {
    if (settle >= len) return dsp_calc_peak_to_peak(data, len);
    return dsp_calc_peak_to_peak(data + settle, len - settle);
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

    // 跳过前 10% 数据（HPF 瞬态响应段），避免瞬态摆动污染峭度计算
    // 1Hz HPF @ 800Hz 采样，瞬态约 0.8 秒 = 640 样本，占 2 秒窗口的 40%
    // 用 10% 作为保守估计，只丢弃最剧烈的起始段
    size_t skip = len / 10;
    if (skip < 1) skip = 1;
    const float *d = data + skip;
    size_t n = len - skip;
    if (n < 4) return 3.0f;

    // Welford 在线算法计算均值和方差（单遍遍历）
    double mean = 0.0;
    double m2 = 0.0;
    for (size_t i = 0; i < n; i++) {
        double delta = (double)d[i] - mean;
        mean += delta / (i + 1);
        double delta2 = (double)d[i] - mean;
        m2 += delta * delta2;
    }
    double var = m2 / n;

    if (var < 1e-20) return 3.0f;  // var² 下溢保护

    // 计算四阶中心矩（用 double 精度）
    double m4 = 0.0;
    for (size_t i = 0; i < n; i++) {
        double diff = (double)d[i] - mean;
        double d2 = diff * diff;
        m4 += d2 * d2;
    }
    m4 /= n;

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

// A compact 256-point radix-2 FFT keeps the uplink payload small while
// providing 3.125 Hz resolution at the current 800 Hz sample rate.
static const size_t DSP_FFT_SIZE = 256;
static const size_t DSP_FFT_HALF = DSP_FFT_SIZE / 2;
static float g_fft_real[DSP_FFT_SIZE];
static float g_fft_imag[DSP_FFT_SIZE];
static float g_fft_magnitude[DSP_FFT_HALF];
static bool g_fft_selected[DSP_FFT_HALF];

size_t dsp_compute_fft_peaks(const float *data, size_t len, float sample_rate,
                             float *freqs, float *amps, size_t max_peaks) {
    if (!data || !freqs || !amps || len == 0 || sample_rate <= 0.0f || max_peaks == 0) {
        return 0;
    }

    const size_t available = len < DSP_FFT_SIZE ? len : DSP_FFT_SIZE;
    const size_t start = len > DSP_FFT_SIZE ? (len - DSP_FFT_SIZE) / 2 : 0;
    double mean = 0.0;
    for (size_t i = 0; i < available; i++) mean += data[start + i];
    mean /= (double)available;

    for (size_t i = 0; i < DSP_FFT_SIZE; i++) {
        const float sample = i < available ? data[start + i] - (float)mean : 0.0f;
        const float window = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * i / (DSP_FFT_SIZE - 1));
        g_fft_real[i] = sample * window;
        g_fft_imag[i] = 0.0f;
    }

    // Bit-reversal permutation.
    for (size_t i = 1, j = 0; i < DSP_FFT_SIZE; i++) {
        size_t bit = DSP_FFT_SIZE >> 1;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) {
            float temp = g_fft_real[i];
            g_fft_real[i] = g_fft_real[j];
            g_fft_real[j] = temp;
            temp = g_fft_imag[i];
            g_fft_imag[i] = g_fft_imag[j];
            g_fft_imag[j] = temp;
        }
    }

    for (size_t length = 2; length <= DSP_FFT_SIZE; length <<= 1) {
        const float angle = -2.0f * (float)M_PI / (float)length;
        const float w_real = cosf(angle);
        const float w_imag = sinf(angle);
        for (size_t offset = 0; offset < DSP_FFT_SIZE; offset += length) {
            float current_real = 1.0f;
            float current_imag = 0.0f;
            const size_t half = length / 2;
            for (size_t i = 0; i < half; i++) {
                const size_t even = offset + i;
                const size_t odd = even + half;
                const float odd_real = current_real * g_fft_real[odd] - current_imag * g_fft_imag[odd];
                const float odd_imag = current_real * g_fft_imag[odd] + current_imag * g_fft_real[odd];
                g_fft_real[odd] = g_fft_real[even] - odd_real;
                g_fft_imag[odd] = g_fft_imag[even] - odd_imag;
                g_fft_real[even] += odd_real;
                g_fft_imag[even] += odd_imag;

                const float next_real = current_real * w_real - current_imag * w_imag;
                current_imag = current_real * w_imag + current_imag * w_real;
                current_real = next_real;
            }
        }
    }

    for (size_t i = 0; i < DSP_FFT_HALF; i++) {
        const float magnitude = sqrtf(g_fft_real[i] * g_fft_real[i] +
                                      g_fft_imag[i] * g_fft_imag[i]);
        // Convert acceleration amplitude (g) to velocity amplitude (mm/s).
        const float frequency = (float)i * sample_rate / DSP_FFT_SIZE;
        g_fft_magnitude[i] = frequency > 0.1f
            ? (2.0f * magnitude / DSP_FFT_SIZE) * 9800.0f /
              (2.0f * (float)M_PI * frequency)
            : 0.0f;
    }
    memset(g_fft_selected, 0, sizeof(g_fft_selected));

    size_t written = 0;
    const size_t output_limit = max_peaks < 16 ? max_peaks : 16;
    while (written < output_limit) {
        int best = -1;
        float best_value = 0.0f;
        for (size_t i = 2; i + 1 < DSP_FFT_HALF; i++) {
            if (g_fft_selected[i] || g_fft_magnitude[i] < g_fft_magnitude[i - 1] ||
                g_fft_magnitude[i] < g_fft_magnitude[i + 1]) {
                continue;
            }
            if (g_fft_magnitude[i] > best_value) {
                best = (int)i;
                best_value = g_fft_magnitude[i];
            }
        }
        if (best < 0 || best_value < 0.0001f) break;

        const float frequency = (float)best * sample_rate / DSP_FFT_SIZE;
        freqs[written] = frequency;
        amps[written] = best_value;
        written++;

        // Suppress neighboring bins so one peak is not reported repeatedly.
        const int begin = best > 2 ? best - 2 : 0;
        const int end = best + 2 < (int)DSP_FFT_HALF ? best + 2 : (int)DSP_FFT_HALF - 1;
        for (int i = begin; i <= end; i++) g_fft_selected[i] = true;
    }
    return written;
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
// 综合特征计算 (v5.1 — 完整 15 参数边缘端计算 + 温度补偿 + 3σ剔除 + 启动暂态抑制)
// =====================================================

void dsp_compute_features(
    const float *accel_x, const float *accel_y, const float *accel_z,
    size_t len, float sample_rate,
    float *x_velocity, float *y_velocity, float *z_velocity,
    float *x_kurtosis, float *y_kurtosis, float *z_kurtosis,
    float *x_accel_peak, float *y_accel_peak, float *z_accel_peak,
    float *x_disp_p2p, float *y_disp_p2p, float *z_disp_p2p,
    float temperature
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
    size_t settle = dsp_settle_samples(len, sample_rate);

    BiquadHPF vel_hpf_x, vel_hpf_y, vel_hpf_z;
    biquad_init(&vel_hpf_x, velocity_hp_cutoff, sample_rate);
    biquad_init(&vel_hpf_y, velocity_hp_cutoff, sample_rate);
    biquad_init(&vel_hpf_z, velocity_hp_cutoff, sample_rate);

    // === X 轴 ===
    memcpy(buf, accel_x, len * sizeof(float));
    // 温度漂移补偿：减去当前温度下的零偏
    if (temp_calib_is_valid()) {
        float bias_x = temp_calib_get_x_bias(temperature);
        for (size_t i = 0; i < len; i++) {
            buf[i] -= bias_x;
        }
    }
    // 3σ 离群值剔除（保护积分不发散）
    reject_outliers_3sigma(buf, len);
    remove_mean(buf, len);  // 预减均值：去除重力 DC 分量，减少 HPF 阶跃瞬态
    dsp_highpass_filter(buf, len, accel_hp_cutoff, sample_rate);
    *x_accel_peak = dsp_calc_settled_peak(buf, len, settle); // 加速度峰值 (g)
    *x_kurtosis = dsp_calc_kurtosis(buf, len);         // 峭度
    dsp_integrate_accel_to_velocity(buf, velocity_x, len, sample_rate);
    for (size_t i = 0; i < len; i++) velocity_x[i] = biquad_process(&vel_hpf_x, velocity_x[i]);
    *x_velocity = dsp_calc_settled_rms(velocity_x, len, settle); // 速度 RMS (mm/s)
    // 位移：对速度积分 → HPF 去漂移 → 峰峰值
    dsp_highpass_filter(velocity_x, len, disp_hp_cutoff, sample_rate);
    float dt = 1.0f / sample_rate;
    buf[settle] = 0.0f;
    for (size_t i = settle + 1; i < len; i++) {
        buf[i] = buf[i-1] + (velocity_x[i] + velocity_x[i-1]) * 0.5f * dt;
    }
    // 速度 mm/s × 秒 = mm，转 μm
    for (size_t i = settle; i < len; i++) buf[i] *= 1000.0f;
    *x_disp_p2p = dsp_calc_settled_peak_to_peak(buf, len, settle); // 位移峰峰值 (μm)

    // === Y 轴 ===
    memcpy(buf, accel_y, len * sizeof(float));
    // 温度漂移补偿：减去当前温度下的零偏
    if (temp_calib_is_valid()) {
        float bias_y = temp_calib_get_y_bias(temperature);
        for (size_t i = 0; i < len; i++) {
            buf[i] -= bias_y;
        }
    }
    // 3σ 离群值剔除（保护积分不发散）
    reject_outliers_3sigma(buf, len);
    remove_mean(buf, len);  // 预减均值：去除重力 DC 分量，减少 HPF 阶跃瞬态
    dsp_highpass_filter(buf, len, accel_hp_cutoff, sample_rate);
    *y_accel_peak = dsp_calc_settled_peak(buf, len, settle);
    *y_kurtosis = dsp_calc_kurtosis(buf, len);
    dsp_integrate_accel_to_velocity(buf, velocity_y, len, sample_rate);
    for (size_t i = 0; i < len; i++) velocity_y[i] = biquad_process(&vel_hpf_y, velocity_y[i]);
    *y_velocity = dsp_calc_settled_rms(velocity_y, len, settle);
    dsp_highpass_filter(velocity_y, len, disp_hp_cutoff, sample_rate);
    buf[settle] = 0.0f;
    for (size_t i = settle + 1; i < len; i++) {
        buf[i] = buf[i-1] + (velocity_y[i] + velocity_y[i-1]) * 0.5f * dt;
    }
    for (size_t i = settle; i < len; i++) buf[i] *= 1000.0f;
    *y_disp_p2p = dsp_calc_settled_peak_to_peak(buf, len, settle);

    // === Z 轴 ===
    memcpy(buf, accel_z, len * sizeof(float));
    // 温度漂移补偿：减去当前温度下的零偏
    if (temp_calib_is_valid()) {
        float bias_z = temp_calib_get_z_bias(temperature);
        for (size_t i = 0; i < len; i++) {
            buf[i] -= bias_z;
        }
    }
    // 3σ 离群值剔除（保护积分不发散）
    reject_outliers_3sigma(buf, len);
    remove_mean(buf, len);  // 预减均值：去除重力 DC 分量，减少 HPF 阶跃瞬态（关键修复：Z轴受1g重力影响最大）
    dsp_highpass_filter(buf, len, accel_hp_cutoff, sample_rate);
    *z_accel_peak = dsp_calc_settled_peak(buf, len, settle);
    *z_kurtosis = dsp_calc_kurtosis(buf, len);
    dsp_integrate_accel_to_velocity(buf, velocity_z, len, sample_rate);
    for (size_t i = 0; i < len; i++) velocity_z[i] = biquad_process(&vel_hpf_z, velocity_z[i]);
    *z_velocity = dsp_calc_settled_rms(velocity_z, len, settle);
    dsp_highpass_filter(velocity_z, len, disp_hp_cutoff, sample_rate);
    buf[settle] = 0.0f;
    for (size_t i = settle + 1; i < len; i++) {
        buf[i] = buf[i-1] + (velocity_z[i] + velocity_z[i-1]) * 0.5f * dt;
    }
    for (size_t i = settle; i < len; i++) buf[i] *= 1000.0f;
    *z_disp_p2p = dsp_calc_settled_peak_to_peak(buf, len, settle);

    free(velocity_x);
    free(velocity_y);
    free(velocity_z);
    free(buf);

    Serial.printf("[%s] v5.1: settle=%lu V=%.2f/%.2f/%.2f Ap=%.3f/%.3f/%.3f Dp=%.1f/%.1f/%.1f K=%.2f/%.2f/%.2f T=%.1f\n",
                  TAG, (unsigned long)settle, *x_velocity, *y_velocity, *z_velocity,
                  *x_accel_peak, *y_accel_peak, *z_accel_peak,
                  *x_disp_p2p, *y_disp_p2p, *z_disp_p2p,
                  *x_kurtosis, *y_kurtosis, *z_kurtosis,
                  temperature);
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
