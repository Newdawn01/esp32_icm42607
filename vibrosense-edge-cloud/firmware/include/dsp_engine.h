/**
 * @file dsp_engine.h
 * @brief 数字信号处理引擎头文件
 * @version 5.1
 *
 * 功能：
 * - 速度有效值 (RMS) 计算
 * - 峭度 (Kurtosis) 计算
 * - 高通滤波
 * - 时域积分（加速度→速度）
 * - 温度漂移补偿
 * - 3σ 离群值剔除
 */

#ifndef DSP_ENGINE_H
#define DSP_ENGINE_H

#include <Arduino.h>
#include "device_defines.h"

/**
 * @brief 计算 RMS (均方根值)
 * @param data 数据数组
 * @param len 数据长度
 * @return RMS 值
 */
float dsp_calc_rms(const float *data, size_t len);

/**
 * @brief 计算峭度 (Kurtosis)
 * @param data 数据数组
 * @param len 数据长度
 * @return 峭度值（正态分布为 3.0）
 */
float dsp_calc_kurtosis(const float *data, size_t len);

/**
 * @brief 计算峰值
 * @param data 数据数组
 * @param len 数据长度
 * @return 峰值
 */
float dsp_calc_peak(const float *data, size_t len);

/**
 * @brief 计算峰峰值
 * @param data 数据数组
 * @param len 数据长度
 * @return 峰峰值
 */
float dsp_calc_peak_to_peak(const float *data, size_t len);

/**
 * @brief 高通滤波器（去除直流分量和低频漂移）
 * @param data 数据数组（原地处理）
 * @param len 数据长度
 * @param cutoff_hz 截止频率 (Hz)
 * @param sample_rate 采样率 (Hz)
 */
void dsp_highpass_filter(float *data, size_t len, float cutoff_hz, float sample_rate);

/**
 * @brief 时域积分（加速度 → 速度）
 * @param accel 加速度数据数组 (g)
 * @param velocity 速度输出数组 (mm/s)
 * @param len 数据长度
 * @param sample_rate 采样率 (Hz)
 */
void dsp_integrate_accel_to_velocity(const float *accel, float *velocity, size_t len, float sample_rate);

/**
 * @brief Compute dominant FFT peaks for one axis.
 * @param data acceleration samples in g
 * @param len number of available samples
 * @param sample_rate sample rate in Hz
 * @param[out] freqs peak frequencies in Hz
 * @param[out] amps peak velocity amplitudes in mm/s
 * @param max_peaks output capacity
 * @return number of peaks written
 */
size_t dsp_compute_fft_peaks(const float *data, size_t len, float sample_rate,
                             float *freqs, float *amps, size_t max_peaks);

/**
 * @brief 综合特征计算（边缘端完整计算）
 * @param accel_x X轴加速度数据
 * @param accel_y Y轴加速度数据
 * @param accel_z Z轴加速度数据
 * @param len 数据长度
 * @param sample_rate 采样率 (Hz)
 * @param[out] x_velocity X轴速度有效值 (mm/s)
 * @param[out] y_velocity Y轴速度有效值 (mm/s)
 * @param[out] z_velocity Z轴速度有效值 (mm/s)
 * @param[out] x_kurtosis X轴峭度
 * @param[out] y_kurtosis Y轴峭度
 * @param[out] z_kurtosis Z轴峭度
 * @param[out] x_accel_peak X轴加速度峰值 (g)
 * @param[out] y_accel_peak Y轴加速度峰值 (g)
 * @param[out] z_accel_peak Z轴加速度峰值 (g)
 * @param[out] x_disp_p2p X轴位移峰峰值 (μm)
 * @param[out] y_disp_p2p Y轴位移峰峰值 (μm)
 * @param[out] z_disp_p2p Z轴位移峰峰值 (μm)
 * @param temperature 当前采样帧温度 (°C)，暂不做温补（Task 3 预留）
 */
void dsp_compute_features(
    const float *accel_x, const float *accel_y, const float *accel_z,
    size_t len, float sample_rate,
    float *x_velocity, float *y_velocity, float *z_velocity,
    float *x_kurtosis, float *y_kurtosis, float *z_kurtosis,
    float *x_accel_peak, float *y_accel_peak, float *z_accel_peak,
    float *x_disp_p2p, float *y_disp_p2p, float *z_disp_p2p,
    float temperature
);

/**
 * @brief 判断报警状态
 * @param x_velocity X轴速度
 * @param y_velocity Y轴速度
 * @param z_velocity Z轴速度
 * @param x_kurtosis X轴峭度
 * @param y_kurtosis Y轴峭度
 * @param z_kurtosis Z轴峭度
 * @param velocity_threshold 速度阈值
 * @param kurtosis_threshold 峭度阈值
 * @return 报警状态码
 */
uint8_t dsp_evaluate_alarm(
    float x_velocity, float y_velocity, float z_velocity,
    float x_kurtosis, float y_kurtosis, float z_kurtosis,
    float velocity_threshold, float kurtosis_threshold
);

#endif // DSP_ENGINE_H
