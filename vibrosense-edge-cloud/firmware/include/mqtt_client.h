/**
 * @file mqtt_client.h
 * @brief MQTT 客户端模块 — 通过已配置的私有 Broker 发布振动数据
 * @version 1.0
 * @date 2026-06-12
 *
 * 功能：
 * - 连接 MQTT Broker（必须通过构建参数配置）
 * - 发布实时特征数据（JSON）
 * - 发布报警事件
 * - 发布设备心跳
 * - 自动重连
 */

#ifndef MQTT_CLIENT_H
#define MQTT_CLIENT_H

#include <Arduino.h>
#include "device_defines.h"

// =====================================================
// MQTT 配置。生产构建必须提供主机、用户名和密码。
// =====================================================
#ifndef MQTT_BROKER_HOST
#define MQTT_BROKER_HOST    ""
#endif
#ifndef MQTT_BROKER_PORT
#define MQTT_BROKER_PORT    1883
#endif
#ifndef MQTT_TOPIC_PREFIX
#define MQTT_TOPIC_PREFIX   "vibe"
#endif
#ifndef MQTT_USERNAME
#define MQTT_USERNAME       ""
#endif
#ifndef MQTT_PASSWORD
#define MQTT_PASSWORD       ""
#endif

// 上线阶段可改为阿里云 IoT 按量付费：
// #define MQTT_BROKER_HOST  "iot-as-mqtt.cn-shanghai.aliyuncs.com"
// #define MQTT_BROKER_PORT  1883
// #define MQTT_USERNAME     "你的设备三元组"
// #define MQTT_PASSWORD     "签名"

// =====================================================
// API 接口
// =====================================================

/**
 * @brief 初始化 MQTT 客户端（在 WiFi 连接成功后调用）
 */
void mqtt_client_init(void);

/**
 * @brief 尝试连接 MQTT Broker（WiFi 连接后调用，内置重连逻辑）
 */
void mqtt_connect(void);

/**
 * @brief 发布实时特征数据（每帧采样完成后调用）
 * @param addr 设备地址
 * @param vx/vy/vz 三轴速度有效值 (mm/s)
 * @param kx/ky/kz 三轴峭度指标
 * @param axp/ayp/azp 三轴加速度峰值 (g)
 * @param dpx/dpy/dpz 三轴位移峰峰值 (μm)
 * @param alarm 报警状态
 * @param temp 温度 (°C)
 * @param battery 电量 (0-100)
 */
void mqtt_publish_data(uint8_t addr,
                       float vx, float vy, float vz,
                       float kx, float ky, float kz,
                       float axp, float ayp, float azp,
                       float dpx, float dpy, float dpz,
                       uint8_t alarm, float temp, uint8_t battery);

/**
 * @brief Publish a downsampled three-axis waveform for cloud visualization.
 * @param x/y/z normalized acceleration samples (g)
 * @param sample_count number of samples in each axis
 * @param sample_rate original sample rate (Hz)
 */
void mqtt_publish_waveform(const float *x, const float *y, const float *z,
                           size_t sample_count, float sample_rate);

/**
 * @brief Publish FFT peak pairs for one axis.
 * @param axis 0=X, 1=Y, 2=Z
 * @param freqs/amps frequency (Hz) and velocity amplitude (mm/s) arrays
 * @param count number of peak pairs
 */
void mqtt_publish_fft(uint8_t axis, const float *freqs, const float *amps,
                      size_t count);

/**
 * @brief 发布报警事件（报警状态变化时调用）
 * @param addr 设备地址
 * @param alarm 当前报警状态
 * @param vx 最大速度值
 * @param temp 当前温度
 */
void mqtt_publish_alarm(uint8_t addr, uint8_t alarm, float vx, float temp);

/**
 * @brief 发布设备心跳（每 30 秒调用一次）
 * @param addr 设备地址
 * @param ip IP 地址字符串
 * @param rssi WiFi 信号强度
 * @param heap 剩余堆内存
 * @param uptime 运行时间（秒）
 * @param sampling 是否正在采样
 */
void mqtt_publish_status(uint8_t addr, const char *ip, int rssi,
                         uint32_t heap, uint32_t uptime, bool sampling);

/**
 * @brief 检查 MQTT 是否已连接 Broker
 * @return true 已连接
 */
bool mqtt_is_connected(void);

/**
 * @brief 获取设备 ID 字符串（MAC 地址后 12 位十六进制）
 * @return 设备 ID 字符串指针
 */
const char *mqtt_get_device_id(void);

#endif // MQTT_CLIENT_H
