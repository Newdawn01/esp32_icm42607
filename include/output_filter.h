/**
 * @file output_filter.h
 * @brief 输出滤波层 — EMA + 中值 + 时间平均 + 报警延迟
 * @version 1.0
 *
 * 功能：
 * - EMA 输出平滑：对每个特征值做 EMA 平滑
 * - 中值滤波：消除偶发尖峰干扰
 * - ISO 10816 时间平均：对速度 RMS 做时间平均
 * - 报警延迟：连续 N 次超阈值才报警
 */

#ifndef OUTPUT_FILTER_H
#define OUTPUT_FILTER_H

#include <Arduino.h>
#include <stdint.h>

// =====================================================
// 滤波参数常量
// =====================================================

// EMA 平滑系数（α = 0.3，约 10 个样本收敛 95%）
#define OUTPUT_FILTER_EMA_ALPHA         0.3f

// 中值滤波窗口大小
#define OUTPUT_FILTER_MEDIAN_WINDOW     5

// ISO 10816 时间平均窗口（秒）
// 如果采样间隔 = 1 分钟、采样时长 = 2 秒，等效于每次输出就是单次测量
// 如果未来增加连续监测模式，时间平均自动生效
#define OUTPUT_FILTER_TIME_AVG_WINDOW   10

// 报警延迟次数（连续 N 次超阈值才报警）
#define OUTPUT_FILTER_ALARM_DELAY       3

// =====================================================
// 滤波状态结构体
// =====================================================

typedef struct {
    // EMA 平滑状态
    bool ema_initialized;
    float ema_velocity_x, ema_velocity_y, ema_velocity_z;
    float ema_kurtosis_x, ema_kurtosis_y, ema_kurtosis_z;
    float ema_accel_peak_x, ema_accel_peak_y, ema_accel_peak_z;
    float ema_disp_p2p_x, ema_disp_p2p_y, ema_disp_p2p_z;

    // 中值滤波状态（滑动窗口）
    uint8_t median_index;
    float median_window_velocity_x[OUTPUT_FILTER_MEDIAN_WINDOW];
    float median_window_velocity_y[OUTPUT_FILTER_MEDIAN_WINDOW];
    float median_window_velocity_z[OUTPUT_FILTER_MEDIAN_WINDOW];
    float median_window_kurtosis_x[OUTPUT_FILTER_MEDIAN_WINDOW];
    float median_window_kurtosis_y[OUTPUT_FILTER_MEDIAN_WINDOW];
    float median_window_kurtosis_z[OUTPUT_FILTER_MEDIAN_WINDOW];
    float median_window_accel_peak_x[OUTPUT_FILTER_MEDIAN_WINDOW];
    float median_window_accel_peak_y[OUTPUT_FILTER_MEDIAN_WINDOW];
    float median_window_accel_peak_z[OUTPUT_FILTER_MEDIAN_WINDOW];
    float median_window_disp_p2p_x[OUTPUT_FILTER_MEDIAN_WINDOW];
    float median_window_disp_p2p_y[OUTPUT_FILTER_MEDIAN_WINDOW];
    float median_window_disp_p2p_z[OUTPUT_FILTER_MEDIAN_WINDOW];
    uint8_t median_count;  // 当前窗口中的有效样本数

    // ISO 10816 时间平均状态
    float time_avg_sum_velocity;
    uint32_t time_avg_count;
    uint32_t time_avg_last_update;  // 上次更新时间 (ms)

    // 报警延迟状态
    uint8_t alarm_delay_count;
    uint8_t last_alarm_status;
} OutputFilterState;

// =====================================================
// 公共接口
// =====================================================

/**
 * @brief 初始化输出滤波器
 */
void output_filter_init(void);

/**
 * @brief 处理一帧特征值数据，返回滤波后的结果
 * @param input_x_velocity X轴速度有效值 (mm/s)
 * @param input_y_velocity Y轴速度有效值 (mm/s)
 * @param input_z_velocity Z轴速度有效值 (mm/s)
 * @param input_x_kurtosis X轴峭度
 * @param input_y_kurtosis Y轴峭度
 * @param input_z_kurtosis Z轴峭度
 * @param input_x_accel_peak X轴加速度峰值 (g)
 * @param input_y_accel_peak Y轴加速度峰值 (g)
 * @param input_z_accel_peak Z轴加速度峰值 (g)
 * @param input_x_disp_p2p X轴位移峰峰值 (μm)
 * @param input_y_disp_p2p Y轴位移峰峰值 (μm)
 * @param input_z_disp_p2p Z轴位移峰峰值 (μm)
 * @param[out] output_x_velocity X轴速度有效值 (mm/s)
 * @param[out] output_y_velocity Y轴速度有效值 (mm/s)
 * @param[out] output_z_velocity Z轴速度有效值 (mm/s)
 * @param[out] output_x_kurtosis X轴峭度
 * @param[out] output_y_kurtosis Y轴峭度
 * @param[out] output_z_kurtosis Z轴峭度
 * @param[out] output_x_accel_peak X轴加速度峰值 (g)
 * @param[out] output_y_accel_peak Y轴加速度峰值 (g)
 * @param[out] output_z_accel_peak Z轴加速度峰值 (g)
 * @param[out] output_x_disp_p2p X轴位移峰峰值 (μm)
 * @param[out] output_y_disp_p2p Y轴位移峰峰值 (μm)
 * @param[out] output_z_disp_p2p Z轴位移峰峰值 (μm)
 * @param velocity_threshold 速度报警阈值 (mm/s)
 * @param kurtosis_threshold 峭度报警阈值
 * @return 滤波后的报警状态码
 */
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
);

/**
 * @brief 获取当前滤波状态（供调试/API 使用）
 */
const OutputFilterState* output_filter_get_state(void);

/**
 * @brief 重置滤波器状态
 */
void output_filter_reset(void);

#endif // OUTPUT_FILTER_H
