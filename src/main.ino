/**
 * @file main.ino
 * @brief ESP32-S3 振动监测边缘计算节点主程序
 * @version 2.0
 * @date 2025-05-25
 *
 * 功能：
 * - ICM-42607-P 传感器数据采集
 * - 边缘计算：速度有效值、峭度计算
 * - LittleFS 本地存储
 * - Web 服务器 + WebSocket 实时通信
 * - mDNS 设备发现
 * - AP 配网
 * - NTP 时间同步
 * - 定时休眠唤醒
 */

#include <Arduino.h>
#include <WiFi.h>
#include <esp_sleep.h>
#include <esp_wifi.h>

#include "device_defines.h"
#include "config_manager.h"
#include "sensor_driver.h"
#include "dsp_engine.h"
#include "storage_manager.h"
#include "web_server.h"
#include "time_sync.h"

// =====================================================
// 全局变量
// =====================================================
static const char *TAG = "MAIN";

// 采样缓冲区（PSRAM）
static float *g_accel_x = NULL;
static float *g_accel_y = NULL;
static float *g_accel_z = NULL;
static size_t g_sample_count = 0;
static size_t g_max_samples = 0;

// 采样状态
static volatile bool g_sampling = false;
static uint32_t g_last_sample_time = 0;

// =====================================================
// 任务句柄
// =====================================================
TaskHandle_t sample_task_handle = NULL;
TaskHandle_t web_task_handle = NULL;

// =====================================================
// 采样任务
// =====================================================
void sample_task(void *pvParameters) {
    Serial.printf("[%s] 采样任务启动\n", TAG);

    float x, y, z;
    size_t sample_idx = 0;

    while (1) {
        if (g_sampling) {
            // 读取传感器数据
            sensor_read_accel(&x, &y, &z);

            // 存入缓冲区
            if (sample_idx < g_max_samples) {
                g_accel_x[sample_idx] = x;
                g_accel_y[sample_idx] = y;
                g_accel_z[sample_idx] = z;
                sample_idx++;
            }

            // 检查是否采集完成
            if (sample_idx >= g_max_samples) {
                g_sampling = false;
                sample_idx = 0;

                // 计算特征值
                float x_vel, y_vel, z_vel;
                float x_kurt, y_kurt, z_kurt;

                // 获取采样率
                float sample_rate = 800.0f;  // 默认 800 Hz
                if (g_config.accel_odr == ACCEL_ODR_1_6KHZ) sample_rate = 1600.0f;
                else if (g_config.accel_odr == ACCEL_ODR_400HZ) sample_rate = 400.0f;
                else if (g_config.accel_odr == ACCEL_ODR_200HZ) sample_rate = 200.0f;

                dsp_compute_features(
                    g_accel_x, g_accel_y, g_accel_z,
                    g_max_samples, sample_rate,
                    &x_vel, &y_vel, &z_vel,
                    &x_kurt, &y_kurt, &z_kurt
                );

                // 判断报警状态
                uint8_t alarm_status = dsp_evaluate_alarm(
                    x_vel, y_vel, z_vel,
                    x_kurt, y_kurt, z_kurt,
                    g_config.velocity_threshold, g_config.kurtosis_threshold
                );

                // 构建 WebSocket 数据包
                FeatureReportPacket packet;
                packet.header = MAGIC_UPLINK;
                packet.cmd = CMD_FEATURE_REPORT;
                packet.device_addr = g_config.device_address;
                packet.alarm_status = alarm_status;
                packet.battery = 100;
                packet.x_velocity = x_vel;
                packet.y_velocity = y_vel;
                packet.z_velocity = z_vel;
                packet.x_kurtosis = x_kurt;
                packet.y_kurtosis = y_kurt;
                packet.z_kurtosis = z_kurt;

                // 通过 WebSocket 广播
                websocket_broadcast_feature(&packet);

                // 保存到 CSV
                CSVDataRow csv_row;
                storage_get_timestamp(csv_row.timestamp);
                csv_row.x_velocity = x_vel;
                csv_row.x_kurtosis = x_kurt;
                csv_row.y_velocity = y_vel;
                csv_row.y_kurtosis = y_kurt;
                csv_row.z_velocity = z_vel;
                csv_row.z_kurtosis = z_kurt;
                csv_row.alarm_status = alarm_status;
                storage_write_csv_row(&csv_row);

                // LED 指示
                if (alarm_status != ALARM_STATUS_NORMAL) {
                    // 报警时闪烁
                    for (int i = 0; i < 5; i++) {
                        digitalWrite(PIN_LED, HIGH);
                        delay(100);
                        digitalWrite(PIN_LED, LOW);
                        delay(100);
                    }
                } else {
                    // 正常时短闪
                    digitalWrite(PIN_LED, HIGH);
                    delay(50);
                    digitalWrite(PIN_LED, LOW);
                }

                Serial.printf("[%s] 特征上报: Vx=%.2f, Vy=%.2f, Vz=%.2f mm/s | "
                              "Kx=%.2f, Ky=%.2f, Kz=%.2f | 报警=%d\n",
                              TAG, x_vel, y_vel, z_vel,
                              x_kurt, y_kurt, z_kurt, alarm_status);
            }

            // 采样间隔（根据 ODR 计算）
            float sample_interval_ms = 1000.0f / 800.0f;  // 默认 800 Hz
            vTaskDelay(pdMS_TO_TICKS(1));  // 最小延迟
        } else {
            // 空闲时等待
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

// =====================================================
// 主循环任务（处理 Web 请求）
// =====================================================
void web_task(void *pvParameters) {
    Serial.printf("[%s] Web 任务启动\n", TAG);

    while (1) {
        // 处理 mDNS
        // MDNS.update();  // 如果需要

        // 检查 WiFi 连接状态
        if (WiFi.getMode() == WIFI_STA && WiFi.status() != WL_CONNECTED) {
            Serial.printf("[%s] WiFi 断开，尝试重连...\n", TAG);
            WiFi.reconnect();
        }

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

// =====================================================
// 初始化采样缓冲区
// =====================================================
bool init_sample_buffer(void) {
    // 计算最大采样数
    // 采样时长 × 采样率
    float sample_rate = 800.0f;
    g_max_samples = (size_t)(g_config.sample_duration_sec * sample_rate);

    // 分配 PSRAM 缓冲区
    size_t buffer_size = g_max_samples * sizeof(float);

    g_accel_x = (float *)ps_malloc(buffer_size);
    g_accel_y = (float *)ps_malloc(buffer_size);
    g_accel_z = (float *)ps_malloc(buffer_size);

    if (!g_accel_x || !g_accel_y || !g_accel_z) {
        Serial.printf("[%s] PSRAM 分配失败!\n", TAG);
        return false;
    }

    Serial.printf("[%s] 采样缓冲区已分配: %d 个样本 × 3 轴 = %d 字节\n",
                  TAG, g_max_samples, buffer_size * 3);

    return true;
}

// =====================================================
// 进入休眠
// =====================================================
void enter_sleep(void) {
    Serial.printf("[%s] 准备进入休眠...\n", TAG);

    // 关闭 WiFi
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);

    // 计算休眠时间
    uint64_t sleep_time_us = (uint64_t)g_config.sample_interval_min * 60ULL * 1000000ULL;

    // 配置唤醒源
    esp_sleep_enable_timer_wakeup(sleep_time_us);

    Serial.printf("[%s] 休眠 %d 分钟后唤醒\n", TAG, g_config.sample_interval_min);
    Serial.flush();

    // 进入深度休眠
    esp_deep_sleep_start();
}

// =====================================================
// setup
// =====================================================
void setup() {
    Serial.begin(115200);
    delay(1000);

    Serial.println("\n========================================");
    Serial.println("  ESP32-S3 振动监测边缘计算节点 v2.0");
    Serial.println("  传感器: ICM-42607-P");
    Serial.println("========================================\n");

    // 初始化 LED
    pinMode(PIN_LED, OUTPUT);
    digitalWrite(PIN_LED, LOW);

    // 初始化配置
    config_init();

    // 初始化存储
    if (!storage_init()) {
        Serial.printf("[%s] 存储初始化失败!\n", TAG);
    }

    // 初始化时间同步
    time_sync_init();

    // 初始化网络
    bool sta_mode = network_init();

    // 初始化传感器
    if (!sensor_init()) {
        Serial.printf("[%s] 传感器初始化失败!\n", TAG);
        // 进入 AP 模式等待配置
        if (WiFi.getMode() != WIFI_AP) {
            enter_ap_mode();
        }
    } else {
        // 传感器自检
        sensor_self_test();
    }

    // 启动 Web 服务器
    web_server_start();

    // 初始化采样缓冲区
    if (!init_sample_buffer()) {
        Serial.printf("[%s] 采样缓冲区初始化失败!\n", TAG);
    }

    // 创建任务
    xTaskCreatePinnedToCore(sample_task, "sample_task", 8192, NULL, 10, &sample_task_handle, 1);
    xTaskCreatePinnedToCore(web_task, "web_task", 4096, NULL, 5, &web_task_handle, 0);

    Serial.printf("[%s] 系统初始化完成\n", TAG);
    Serial.printf("[%s] IP 地址: %s\n", TAG, wifi_get_ip().c_str());
    Serial.printf("[%s] 访问 http://%s.local 或 http://%s\n",
                  TAG, "vibe-sensor", wifi_get_ip().c_str());
}

// =====================================================
// loop
// =====================================================
void loop() {
    static uint32_t last_sample_trigger = 0;

    // 触发采样（每分钟一次）
    uint32_t now = millis();
    if (now - last_sample_trigger >= 60000) {
        last_sample_trigger = now;

        if (!g_sampling) {
            g_sampling = true;
            g_sample_count = 0;
            Serial.printf("[%s] 开始采样...\n", TAG);
        }
    }

    // 检查是否需要进入休眠（定时模式）
    // 注意：这里暂时不启用休眠，保持持续运行
    // 如果需要定时休眠，取消下面的注释
    /*
    static uint32_t boot_time = millis();
    if (g_config.sample_interval_min > 0) {
        uint32_t active_time_ms = g_config.sample_duration_sec * 1000 + 5000; // 额外 5 秒处理时间
        if (millis() - boot_time > active_time_ms) {
            enter_sleep();
        }
    }
    */

    vTaskDelay(pdMS_TO_TICKS(100));
}
