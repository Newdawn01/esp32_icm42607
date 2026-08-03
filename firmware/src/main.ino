/**
 * @file main.ino
 * @brief ESP32-S3 vibration monitoring edge node v5.1
 *        周期采样模式：由配置控制；当前验证默认 12 秒，其余时间传感器休眠
 *        FIFO + FreeRTOS 双任务架构
 */

#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_sleep.h>
#include <esp_task_wdt.h>
#include <esp_ota_ops.h>
#include "config_manager.h"
#include "sensor_driver.h"
#include "storage_manager.h"
#include "time_sync.h"
#include "web_server.h"
#include "dsp_engine.h"
#include "baseline_manager.h"
#include "temp_calib_manager.h"
#include "output_filter.h"
#include "auto_version.h"
#include "mqtt_client.h"

// =====================================================
// 运行时采样参数（从 g_config 动态计算）
// =====================================================
static uint32_t g_sample_rate = 800;           // 当前采样率 (Hz)
static uint32_t g_sample_buffer_size = 800;    // 每帧样本数 = rate × duration
static uint8_t g_startup_warmup_frames_remaining = STARTUP_WARMUP_FRAMES;

// ODR 寄存器值 → 实际 Hz 映射
static uint32_t odr_to_hz(uint8_t odr) {
    switch (odr) {
        case 0x05: return 1600;
        case 0x06: return 800;
        case 0x07: return 400;
        case 0x08: return 200;
        case 0x09: return 100;
        case 0x0A: return 50;
        case 0x0B: return 25;
        case 0x0C: return 12;
        default:   return 800;
    }
}

// 更新运行时采样参数
static void update_sample_params(void) {
    g_sample_rate = odr_to_hz(g_config.accel_odr);
    g_sample_buffer_size = g_sample_rate * g_config.sample_duration_sec;
    // 限制最大缓冲区（ESP32 SRAM 有限，float × 3 轴 × 样本数）
    if (g_sample_buffer_size > 16000) g_sample_buffer_size = 16000;
    Serial.printf("[MAIN] 采样参数: %lu Hz × %lu sec = %lu samples\n",
                  g_sample_rate, g_config.sample_duration_sec, g_sample_buffer_size);
}

// =====================================================
// FreeRTOS 任务间通信
// =====================================================
struct DataMsg {
    int16_t *buf;
    uint16_t samples;
};

// 双缓冲区
static int16_t raw_buf_a[FIFO_WATERMARK_SAMPLES * 3];
static int16_t raw_buf_b[FIFO_WATERMARK_SAMPLES * 3];
static volatile int16_t *write_buf = raw_buf_a;
static volatile int16_t *read_buf  = raw_buf_b;

static QueueHandle_t xDataQueue = NULL;

// 任务句柄
static TaskHandle_t sampler_task_handle = NULL;
static TaskHandle_t web_task_handle = NULL;

// 统计
static volatile uint32_t fifo_drain_count = 0;
static volatile uint32_t total_samples = 0;

// =====================================================
// 周期采样控制
// =====================================================
volatile bool g_sampling_active = false;  // sampler_task 采样开关
volatile bool g_immediate_sample_requested = false;
volatile bool g_self_test_requested = false;

// MQTT callbacks only set these flags. The web task performs sensor I/O so
// the MQTT callback never races the sampler task on the SPI bus.
void request_immediate_sampling(void) {
    g_immediate_sample_requested = true;
}

void request_self_test(void) {
    g_self_test_requested = true;
}

// =====================================================
// INT1 中断服务程序 — FIFO 水位达到阈值时触发
// =====================================================
void IRAM_ATTR on_fifo_wtm_interrupt() {
    if (!g_sampling_active) return;  // 非采样窗口忽略中断
    BaseType_t high_task_awoken = pdFALSE;
    vTaskNotifyGiveFromISR(sampler_task_handle, &high_task_awoken);
    if (high_task_awoken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

// =====================================================
// sampler_task (Core 1) — FIFO 采样任务
// 仅在 g_sampling_active=true 时工作
// =====================================================
void sampler_task(void *pvParameters) {
    uint32_t last_report = millis();
    // 不注册 WDT — web_task 已有采样超时保护

    Serial.println("[SAMPLER] Task started on Core 1 (periodic mode)");

    while (1) {
        // 等待采样窗口开启
        if (!g_sampling_active) {
            vTaskDelay(pdMS_TO_TICKS(1000));  // 空闲时休眠 1 秒，避免 WDT
            continue;
        }

        // 等待 FIFO 水位中断通知，超时 200ms 后轮询
        bool from_interrupt = (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200)) == pdTRUE);

        // 采样窗口可能在等待期间关闭
        if (!g_sampling_active) continue;

        // 读取 FIFO 中所有可用数据
        while (g_sampling_active) {
            uint8_t int_status = sensor_read_reg(ICM42607_REG_INT_STATUS);
            bool wtm_flag = (int_status & INT_STATUS_FIFO_THS) != 0;

            if (!wtm_flag) {
                uint16_t available = sensor_fifo_level();
                if (available < FIFO_WATERMARK_SAMPLES) break;
            }

            fifo_drain_count++;

            uint16_t read_samples = sensor_fifo_burst_read(
                (int16_t *)write_buf, FIFO_WATERMARK_SAMPLES);

            if (read_samples == 0) break;
            total_samples += read_samples;

            DataMsg msg;
            msg.buf = (int16_t *)write_buf;
            msg.samples = read_samples;

            volatile int16_t *tmp = read_buf;
            read_buf = write_buf;
            write_buf = tmp;

            if (xQueueSend(xDataQueue, &msg, pdMS_TO_TICKS(5)) != pdPASS) {
                // 队列满，丢弃
            }
            taskYIELD();
        }

        // 定期打印状态
        if (millis() - last_report >= 10000) {
            last_report = millis();
            Serial.printf("[SAMPLER] active=%d | drain:%lu | total_samp:%lu | FIFO:%d\n",
                          g_sampling_active, fifo_drain_count, total_samples,
                          sensor_fifo_level());
            Serial.flush();
        }
    }
}

// =====================================================
// web_task (Core 0) — 网络 + DSP + 周期调度
// =====================================================
void web_task(void *pvParameters) {
    esp_task_wdt_add(NULL);  // 注册到 WDT

    // DSP 特征值缓冲区（动态大小，最大 16000）
    static float *accel_x = NULL;
    static float *accel_y = NULL;
    static float *accel_z = NULL;
    static uint32_t alloc_size = 0;

    // 分配 DSP 缓冲区
    alloc_size = g_sample_buffer_size;
    accel_x = (float *)malloc(alloc_size * sizeof(float));
    accel_y = (float *)malloc(alloc_size * sizeof(float));
    accel_z = (float *)malloc(alloc_size * sizeof(float));
    if (!accel_x || !accel_y || !accel_z) {
        Serial.println("[WEB] DSP 缓冲区分配失败!");
        vTaskDelete(NULL);
        return;
    }

    static size_t sample_index = 0;
    unsigned long last_sample_ms = 0;        // 上次采样开始时间
    unsigned long last_interval_ms = millis(); // 上次采样间隔计时
    bool sampling_done_this_cycle = false;    // 本周期是否已完成采样

    // 初始化输出滤波器
    output_filter_init();
    
    Serial.println("[WEB] Web task started on Core 0 (periodic scheduler)");

    while (1) {
        // ========================================
        // 周期调度：按 sample_interval_sec 触发采样
        // ========================================
        unsigned long now = millis();
        unsigned long interval_ms = (unsigned long)g_config.sample_interval_sec * 1000UL;

        // Execute self-test outside the MQTT callback and outside a sampling window.
        if (!g_sampling_active && g_self_test_requested) {
            g_self_test_requested = false;
            Serial.println("[WEB] Self-test requested");
            sensor_wakeup();
            bool self_test_ok = sensor_self_test();
            sensor_enter_low_power();
            Serial.printf("[WEB] Self-test result: %s\n", self_test_ok ? "PASS" : "FAIL");
        }

        // 间隔时间到达，重置周期标志
        if (!g_sampling_active && sampling_done_this_cycle &&
            (now - last_interval_ms >= interval_ms)) {
            sampling_done_this_cycle = false;
            Serial.println("[WEB] 采样间隔到达，准备下一次采样");
        }

        // A remote acquire command bypasses the periodic interval once.
        bool immediate_sample = false;
        if (!g_sampling_active && g_immediate_sample_requested) {
            g_immediate_sample_requested = false;
            immediate_sample = true;
            Serial.println("[WEB] Immediate sampling requested");
        }

        // 检查是否到达采样时间，或执行一次远程立即采集
        if (!g_sampling_active &&
            (immediate_sample || (!sampling_done_this_cycle &&
                                  (now - last_interval_ms >= interval_ms)))) {
            // 启动采样窗口
            Serial.printf("[WEB] === %s sampling window opened (interval %d sec) ===\n",
                          immediate_sample ? "Immediate" : "Periodic",
                          g_config.sample_interval_sec);
            update_sample_params();

            // 如果缓冲区大小变化，重新分配（安全 realloc）
            if (g_sample_buffer_size != alloc_size) {
                size_t new_size = g_sample_buffer_size;
                float *tmp_x = (float *)realloc(accel_x, new_size * sizeof(float));
                float *tmp_y = (float *)realloc(accel_y, new_size * sizeof(float));
                float *tmp_z = (float *)realloc(accel_z, new_size * sizeof(float));
                if (tmp_x && tmp_y && tmp_z) {
                    accel_x = tmp_x;
                    accel_y = tmp_y;
                    accel_z = tmp_z;
                    alloc_size = new_size;
                } else {
                    // realloc 失败，保留旧缓冲区，降级运行
                    if (tmp_x && tmp_x != accel_x) free(tmp_x);
                    if (tmp_y && tmp_y != accel_y) free(tmp_y);
                    if (tmp_z && tmp_z != accel_z) free(tmp_z);
                    Serial.printf("[WEB] WARNING: realloc 失败，使用旧缓冲区 (%lu)\n", alloc_size);
                    g_sample_buffer_size = alloc_size;  // 回退到旧大小
                }
            }

            sample_index = 0;
            sampling_done_this_cycle = false;

            // 唤醒传感器
            sensor_wakeup();
            delay(10);  // 等待传感器稳定

            // 首次启动温度校准（IDLE 状态时自动触发）
            if (temp_calib_get_state() == TEMP_CALIB_IDLE) {
                temp_calib_start();
            }

            // 清空 FIFO
            sensor_write_reg(ICM42607_REG_FIFO_CONFIG1,
                             FIFO_CONFIG1_STREAM | FIFO_CONFIG1_BYPASS);
            delayMicroseconds(100);
            sensor_write_reg(ICM42607_REG_FIFO_CONFIG1,
                             FIFO_CONFIG1_STREAM | FIFO_CONFIG1_NORMAL);
            delay(1);

            // 清空队列中残留数据
            DataMsg dummy;
            while (xQueueReceive(xDataQueue, &dummy, 0) == pdTRUE) {}

            // 开启采样
            g_sampling_active = true;
            last_sample_ms = millis();
        }

        // 采样超时保护（防止传感器故障导致永久采样）+ 自动重试
        if (g_sampling_active && (millis() - last_sample_ms > g_config.sample_duration_sec * 2000UL)) {
            static uint8_t sensor_fail_count = 0;
            sensor_fail_count++;
            Serial.printf("[WEB] 采样超时，强制关闭 (连续失败 %d 次)\n", sensor_fail_count);
            g_sampling_active = false;
            sensor_enter_low_power();
            sampling_done_this_cycle = true;
            last_interval_ms = millis();

            // 连续失败 3 次：重置传感器硬件
            if (sensor_fail_count >= 3) {
                Serial.println("[WEB] 传感器连续故障，执行硬件重置...");
                sensor_fail_count = 0;
                // 重新初始化传感器
                sensor_init();
                sensor_init_fifo(FIFO_WATERMARK_SAMPLES);
                sensor_enter_low_power();
                Serial.println("[WEB] 传感器重置完成");
            }
        }

        // ========================================
        // 处理采样数据
        // ========================================
        DataMsg msg;
        if (xQueueReceive(xDataQueue, &msg, pdMS_TO_TICKS(50)) == pdTRUE) {
            float sens = sensor_get_accel_sensitivity(g_config.accel_fs);
            for (uint16_t i = 0; i < msg.samples && sample_index < g_sample_buffer_size; i++) {
                accel_x[sample_index] = msg.buf[i * 3 + 0] / sens;
                accel_y[sample_index] = msg.buf[i * 3 + 1] / sens;
                accel_z[sample_index] = msg.buf[i * 3 + 2] / sens;
                sample_index++;
            }

            // 采满一帧
            if (sample_index >= g_sample_buffer_size) {
                // 关闭采样，传感器进入低功耗
                g_sampling_active = false;
                sensor_enter_low_power();
                sampling_done_this_cycle = true;
                last_interval_ms = millis();
                sample_index = 0;

                Serial.printf("[WEB] 采样完成，%lu samples，开始 DSP 计算\n", g_sample_buffer_size);
                Serial.printf("[WEB] 下次采样将在 %d 秒后\n", g_config.sample_interval_sec);

                // 读取温度（采样完成后传感器仍在活跃状态）
                float temperature = sensor_read_temp();
                // 合理性检查：ICM-42607-P 温度范围 -40°C ~ +85°C
                if (temperature < -40.0f || temperature > 85.0f || isnan(temperature)) {
                    Serial.printf("[WEB] 温度值异常 %.1f°C，置为 0.0f\n", temperature);
                    temperature = 0.0f;
                }

                // === 温度校准：喂入帧数据 ===
                // 计算本帧加速度均值和标准差（用于校准振动检测）
                float frame_mean_x = 0.0f, frame_mean_y = 0.0f, frame_mean_z = 0.0f;
                float frame_var = 0.0f;
                for (uint32_t i = 0; i < g_sample_buffer_size; i++) {
                    frame_mean_x += accel_x[i];
                    frame_mean_y += accel_y[i];
                    frame_mean_z += accel_z[i];
                }
                frame_mean_x /= (float)g_sample_buffer_size;
                frame_mean_y /= (float)g_sample_buffer_size;
                frame_mean_z /= (float)g_sample_buffer_size;
                // 三轴合并标准差（用于振动检测）
                for (uint32_t i = 0; i < g_sample_buffer_size; i++) {
                    float dx = accel_x[i] - frame_mean_x;
                    float dy = accel_y[i] - frame_mean_y;
                    float dz = accel_z[i] - frame_mean_z;
                    frame_var += (dx*dx + dy*dy + dz*dz);
                }
                float frame_std = sqrtf(frame_var / ((float)g_sample_buffer_size * 3.0f));

                // 喂入校准管理器（状态机内部判断是否在校准中）
                temp_calib_feed_frame(frame_mean_x, frame_mean_y, frame_mean_z,
                                      frame_std, temperature);

                float vx, vy, vz, kx, ky, kz;
                float axp, ayp, azp, dpx, dpy, dpz;
                dsp_compute_features(accel_x, accel_y, accel_z,
                                   g_sample_buffer_size, g_sample_rate,
                                   &vx, &vy, &vz, &kx, &ky, &kz,
                                   &axp, &ayp, &azp, &dpx, &dpy, &dpz,
                                   temperature);

                // 输出滤波（EMA + 中值 + 时间平均 + 报警延迟）
                float filtered_vx, filtered_vy, filtered_vz;
                float filtered_kx, filtered_ky, filtered_kz;
                float filtered_axp, filtered_ayp, filtered_azp;
                float filtered_dpx, filtered_dpy, filtered_dpz;
                uint8_t alarm = output_filter_process(vx, vy, vz, kx, ky, kz,
                                                    axp, ayp, azp, dpx, dpy, dpz,
                                                    &filtered_vx, &filtered_vy, &filtered_vz,
                                                    &filtered_kx, &filtered_ky, &filtered_kz,
                                                    &filtered_axp, &filtered_ayp, &filtered_azp,
                                                    &filtered_dpx, &filtered_dpy, &filtered_dpz,
                                                    g_config.velocity_threshold,
                                                    g_config.kurtosis_threshold);
                
                // 使用滤波后的值
                vx = filtered_vx;
                vy = filtered_vy;
                vz = filtered_vz;
                kx = filtered_kx;
                ky = filtered_ky;
                kz = filtered_kz;
                axp = filtered_axp;
                ayp = filtered_ayp;
                azp = filtered_azp;
                dpx = filtered_dpx;
                dpy = filtered_dpy;
                dpz = filtered_dpz;

                const bool startup_warmup = g_startup_warmup_frames_remaining > 0;
                if (startup_warmup) {
                    const uint8_t warmup_index = STARTUP_WARMUP_FRAMES - g_startup_warmup_frames_remaining + 1;
                    g_startup_warmup_frames_remaining--;
                    Serial.printf("[WEB] 启动预热帧 %u/%u，跳过正式上报、报警、基线和温漂在线学习\n",
                                  warmup_index, STARTUP_WARMUP_FRAMES);
                } else {
                // 基线追踪：仅在正常状态下学习
                float max_v = fmaxf(fmaxf(vx, vy), vz);
                float max_k = fmaxf(fmaxf(kx, ky), kz);
                baseline_update(max_v, max_k, alarm, temperature);

                // 温度校准在线学习：根据观测数据微调温漂系数
                temp_calib_learn(frame_mean_x, frame_mean_y, frame_mean_z,
                                 temperature, alarm);

                // 如果自适应阈值已启用且基线已生效，用自适应阈值重新判断
                if (baseline_is_enabled() && baseline_is_valid()) {
                    alarm = dsp_evaluate_alarm(vx, vy, vz, kx, ky, kz,
                                              baseline_get_velocity_threshold(),
                                              baseline_get_kurtosis_threshold());
                }

                // WebSocket 广播特征值（53 字节）
                FeatureReportPacket report;
                report.header = MAGIC_UPLINK;
                report.cmd = CMD_FEATURE_REPORT;
                report.device_addr = g_config.device_address;
                report.alarm_status = alarm;
                report.battery = 100;
                report.x_velocity = vx;
                report.y_velocity = vy;
                report.z_velocity = vz;
                report.x_kurtosis = kx;
                report.y_kurtosis = ky;
                report.z_kurtosis = kz;
                report.x_accel_peak = axp;
                report.y_accel_peak = ayp;
                report.z_accel_peak = azp;
                report.x_disp_p2p = dpx;
                report.y_disp_p2p = dpy;
                report.z_disp_p2p = dpz;
                websocket_broadcast_feature(&report);

                // 温度独立 JSON 推送（不在 53 字节二进制包内）
                websocket_broadcast_temp(temperature);

                // MQTT 发布（JSON 格式，发往已配置的私有 Broker）
                mqtt_publish_data(g_config.device_address,
                                  vx, vy, vz, kx, ky, kz,
                                  axp, ayp, azp, dpx, dpy, dpz,
                                  alarm, temperature, 100);

                // Send a bounded downsampled frame for cloud waveform visualization.
                mqtt_publish_waveform(accel_x, accel_y, accel_z,
                                      g_sample_buffer_size, g_sample_rate);

                // Compute and publish dominant frequency peaks for each axis.
                float fft_freq_x[16], fft_amp_x[16];
                float fft_freq_y[16], fft_amp_y[16];
                float fft_freq_z[16], fft_amp_z[16];
                size_t fft_count_x = dsp_compute_fft_peaks(
                    accel_x, g_sample_buffer_size, g_sample_rate,
                    fft_freq_x, fft_amp_x, 16);
                size_t fft_count_y = dsp_compute_fft_peaks(
                    accel_y, g_sample_buffer_size, g_sample_rate,
                    fft_freq_y, fft_amp_y, 16);
                size_t fft_count_z = dsp_compute_fft_peaks(
                    accel_z, g_sample_buffer_size, g_sample_rate,
                    fft_freq_z, fft_amp_z, 16);
                mqtt_publish_fft(0, fft_freq_x, fft_amp_x, fft_count_x);
                mqtt_publish_fft(1, fft_freq_y, fft_amp_y, fft_count_y);
                mqtt_publish_fft(2, fft_freq_z, fft_amp_z, fft_count_z);

                // MQTT 报警事件（仅状态变化时发布）
                mqtt_publish_alarm(g_config.device_address, alarm, max_v, temperature);

                // 写 CSV 历史记录
                CSVDataRow row;
                storage_get_timestamp(row.timestamp);
                row.x_velocity = vx;
                row.x_kurtosis = kx;
                row.x_accel_peak = axp;
                row.x_disp_p2p = dpx;
                row.y_velocity = vy;
                row.y_kurtosis = ky;
                row.y_accel_peak = ayp;
                row.y_disp_p2p = dpy;
                row.z_velocity = vz;
                row.z_kurtosis = kz;
                row.z_accel_peak = azp;
                row.z_disp_p2p = dpz;
                row.alarm_status = alarm;
                row.temperature = temperature;
                storage_write_csv_row(&row);

                Serial.printf("[WEB] 广播+CSV: V=%.2f/%.2f/%.2f K=%.1f/%.1f/%.1f Ap=%.3f/%.3f/%.3f Dp=%.1f/%.1f/%.1f alarm=%d T=%.1f\n",
                              vx, vy, vz, kx, ky, kz, axp, ayp, azp, dpx, dpy, dpz, alarm, temperature);
                }
            }
        }

        // 采样窗口关闭后清理队列
        if (!g_sampling_active && sampling_done_this_cycle) {
            DataMsg leftover;
            while (xQueueReceive(xDataQueue, &leftover, 0) == pdTRUE) {}
        }

        // WiFi 重连（指数退避：2s→4s→8s，3次失败后切 AP 模式，总计约 14 秒）
        if (WiFi.getMode() == WIFI_STA && WiFi.status() != WL_CONNECTED) {
            static unsigned long last_reconnect = 0;
            static uint8_t reconnect_fail_count = 0;
            // 指数退避：2s, 4s, 8s（最小 2 秒，最大 8 秒）
            unsigned long backoff_ms = min(2000UL * (1UL << reconnect_fail_count), 8000UL);
            if (millis() - last_reconnect > backoff_ms) {
                WiFi.reconnect();
                last_reconnect = millis();
                reconnect_fail_count++;
                Serial.printf("[WEB] WiFi 重连尝试 %d/3 (退避 %lu ms)\n", reconnect_fail_count, backoff_ms);
                if (reconnect_fail_count >= 3) {
                    Serial.println("[WEB] WiFi 重连失败 3 次，切换 AP 配网模式");
                    reconnect_fail_count = 0;
                    WiFi.disconnect();
                    enter_ap_mode();
                }
            }
        } else if (WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED) {
            // 重连成功，重置计数器
            static bool was_connected = true;
            if (!was_connected) {
                Serial.printf("[WEB] WiFi 重连成功: %s\n", WiFi.localIP().toString().c_str());
            }
            was_connected = true;
        }

        // MQTT 保持连接（WiFi 连接后自动尝试连接 Broker）
        if (WiFi.status() == WL_CONNECTED) {
            mqtt_connect();
        }

        // 定期心跳
        static unsigned long last_heartbeat = 0;
        if (millis() - last_heartbeat > 30000) {
            last_heartbeat = millis();
            String ip = wifi_get_ip();
            const char *wifi_mode = (WiFi.getMode() == WIFI_STA) ? "STA" : "AP";
            int rssi = (WiFi.getMode() == WIFI_STA) ? WiFi.RSSI() : 0;
            unsigned long next_sample_sec = 0;
            if (!g_sampling_active) {
                unsigned long elapsed = millis() - last_interval_ms;
                unsigned long interval = (unsigned long)g_config.sample_interval_sec * 1000UL;
                next_sample_sec = (elapsed < interval) ? (interval - elapsed) / 1000 : 0;
            }
            Serial.printf("[WEB] active=%d next=%lus | WiFi=%s IP=%s RSSI=%d | heap=%u\n",
                          g_sampling_active, next_sample_sec,
                          wifi_mode, ip.c_str(), rssi, ESP.getFreeHeap());

            // MQTT 心跳（同时发布设备状态，retain=true 供新订阅者查看）
            mqtt_publish_status(g_config.device_address, ip.c_str(), rssi,
                                ESP.getFreeHeap(), millis() / 1000, g_sampling_active);
        }

        esp_task_wdt_reset();
        vTaskDelay(1);
    }
}

// =====================================================
// setup
// =====================================================
void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.printf("\n=== ESP32-S3 Vibration Monitor %s ===\n", FW_VERSION);
    Serial.printf("=== Commit: %s | Built: %s ===\n", FW_COMMIT, FW_BUILD_TIME);
    Serial.println("=== Periodic Sampling Mode ===");

    // OTA 启动验证：标记当前固件为有效（防止回滚死循环）
    esp_ota_mark_app_valid_cancel_rollback();
    Serial.printf("[OTA] 当前分区已标记为有效\n");

    // 初始化 Task WDT（超时 30 秒，触发 panic 重启）
    esp_task_wdt_init(30, true);

    // Step 1: Config
    Serial.println("[1] config_init...");
    config_init();

    // 恢复出厂：启动时按住 BOOT 按钮（GPIO0）3 秒
    pinMode(0, INPUT_PULLUP);
    if (digitalRead(0) == LOW) {
        unsigned long press_start = millis();
        Serial.println("[RESET] 检测到 BOOT 按钮按下，等待 3 秒确认...");
        while (digitalRead(0) == LOW && (millis() - press_start) < 3000) {
            delay(100);
        }
        if (millis() - press_start >= 3000) {
            Serial.println("[RESET] 恢复出厂设置！");
            config_reset();
            Serial.println("[RESET] 已恢复默认配置（管理员密码需通过私有构建配置），重启中...");
            delay(500);
            ESP.restart();
        } else {
            Serial.println("[RESET] 按钮释放，跳过恢复");
        }
    }
    update_sample_params();
    Serial.println("[1] DONE");

    // Step 1.5: Baseline
    Serial.println("[1.5] baseline_init...");
    baseline_init();
    Serial.println("[1.5] DONE");

    // Step 1.6: Temperature Calibration
    Serial.println("[1.6] temp_calib_init...");
    temp_calib_init();
    Serial.println("[1.6] DONE");

    // Step 2: Storage
    Serial.println("[2] storage_init...");
    if (!storage_init()) {
        Serial.println("[2] FAILED — continuing");
    } else {
        Serial.println("[2] DONE");
    }

    // Step 3: Sensor + SPI mutex
    Serial.println("[3] spi_mutex_init...");
    spi_mutex_init();
    Serial.println("[3] sensor_init...");
    if (!sensor_init()) {
        Serial.println("[3] sensor_init FAILED");
        while (1) delay(1000);
    }
    Serial.println("[3] DONE");

    // Step 4: FIFO
    Serial.println("[4] sensor_init_fifo...");
    if (!sensor_init_fifo(FIFO_WATERMARK_SAMPLES)) {
        Serial.println("[4] FIFO init FAILED");
    } else {
        Serial.println("[4] DONE");
    }

    // 立即进入低功耗（等待第一个采样周期）
    sensor_enter_low_power();
    Serial.println("[4] Sensor entered low power mode");

    // Step 5: Network
    Serial.println("[5] network_init...");
    bool is_sta_mode = network_init();
    Serial.printf("[5] DONE (sta=%d)\n", is_sta_mode);

    // Step 5.5: MQTT
    Serial.println("[5.5] mqtt_client_init...");
    mqtt_client_init();
    Serial.println("[5.5] DONE");

    // Step 6: Time sync
    Serial.println("[6] time_sync...");
    time_sync_init();
    if (is_sta_mode) time_sync_ntp();
    Serial.println("[6] DONE");

    // Step 7: Web server
    Serial.println("[7] web_server_start...");
    web_server_start();
    Serial.println("[7] DONE");

    // Step 8: 创建队列和任务
    Serial.println("[8] Creating FreeRTOS tasks...");
    xDataQueue = xQueueCreate(5, sizeof(DataMsg));

    pinMode(PIN_INT1, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(PIN_INT1), on_fifo_wtm_interrupt, RISING);

    xTaskCreatePinnedToCore(sampler_task, "sampler_task", 4096, NULL, 15,
                            &sampler_task_handle, 1);
    xTaskCreatePinnedToCore(web_task, "web_task", 8192, NULL, 10,
                            &web_task_handle, 0);

    Serial.println("[8] Tasks created");

    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);  // 轻度休眠，保持连接稳定

    Serial.println("=== System Ready (Periodic Mode) ===");
    Serial.printf("IP: %s\n", wifi_get_ip().c_str());
    Serial.printf("采样: %lu Hz × %d sec, 间隔 %d sec\n",
                  g_sample_rate, g_config.sample_duration_sec, g_config.sample_interval_sec);
    Serial.flush();
}

void loop() {
    vTaskDelay(pdMS_TO_TICKS(1000));
}
