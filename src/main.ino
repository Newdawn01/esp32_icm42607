/**
 * @file main.ino
 * @brief ESP32-S3 vibration monitoring edge node v3.0
 *        FIFO + FreeRTOS dual-task architecture
 *        参照 IIS3DWB 驱动架构设计
 */

#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_sleep.h>
#include <esp_task_wdt.h>
#include "config_manager.h"
#include "sensor_driver.h"
#include "storage_manager.h"
#include "time_sync.h"
#include "web_server.h"
#include "dsp_engine.h"

// =====================================================
// 采样参数
// =====================================================
#define SAMPLE_RATE          800
#define SAMPLE_DURATION_SEC  1
#define REPORT_INTERVAL_SEC  60
#define SAMPLE_BUFFER_SIZE   (SAMPLE_RATE * SAMPLE_DURATION_SEC)

// =====================================================
// FreeRTOS 任务间通信
// 参照 IIS3DWB 的 DataMsg + xDataQueue 模式
// =====================================================
struct DataMsg {
    int16_t *buf;      // 指向数据缓冲区
    uint16_t samples;  // 样本数 (每样本3个int16: X,Y,Z)
};

// 双缓冲区 (参照 IIS3DWB 的 raw_data_buf_a/b)
static int16_t raw_buf_a[FIFO_WATERMARK_SAMPLES * 3];  // 128 samples × 3 axes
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
// INT1 中断服务程序 — FIFO 水位达到阈值时触发
// 参照 IIS3DWB 的 onSensorInterrupt:
//   vTaskNotifyGiveFromISR 唤醒 sampler_task
// =====================================================
void IRAM_ATTR on_fifo_wtm_interrupt() {
    BaseType_t high_task_awoken = pdFALSE;
    vTaskNotifyGiveFromISR(sampler_task_handle, &high_task_awoken);
    if (high_task_awoken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

// =====================================================
// sampler_task (Core 1) — FIFO 采样任务
// 参照 IIS3DWB 的 sampler_task:
//   等待 FIFO WTM 中断 → burst 读取 → 交换缓冲区 → 入队列
// =====================================================
void sampler_task(void *pvParameters) {
    uint32_t interrupt_count = 0;
    uint32_t poll_count = 0;
    uint32_t last_report = millis();

    // 清空 FIFO 残留数据 (参照 IIS3DWB: Bypass→Stream)
    sensor_write_reg(ICM42607_REG_FIFO_CONFIG1,
                     FIFO_CONFIG1_STREAM | FIFO_CONFIG1_BYPASS);
    delayMicroseconds(100);
    sensor_write_reg(ICM42607_REG_FIFO_CONFIG1,
                     FIFO_CONFIG1_STREAM | FIFO_CONFIG1_NORMAL);
    delay(1);

    Serial.println("[SAMPLER] FIFO cleared, task started on Core 1");

    while (1) {
        // 等待 FIFO 水位中断通知，超时 200ms 后轮询
        // FIFO 128 样本 @ 800Hz = 160ms，超时略大于此值让中断优先触发
        bool from_interrupt = (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200)) == pdTRUE);
        if (from_interrupt) {
            interrupt_count++;
        } else {
            poll_count++;
        }

        // 使用水位标志判断 FIFO 是否有足够数据 (参照 IIS3DWB)
        // IIS3DWB: 检查 FIFO_STATUS2 bit7 (fifo_wtm_ia)
        // ICM-42607: 检查 INT_STATUS (0x3A) bit2 (FIFO_THS_INT)
        // 水位触发方式保证每次读 128 帧批处理，避免频繁小包
        while (1) {
            // 方式1: 检查水位标志 (INT_STATUS bit2)
            uint8_t int_status = sensor_read_reg(ICM42607_REG_INT_STATUS);
            bool wtm_flag = (int_status & INT_STATUS_FIFO_THS) != 0;

            // 方式2: 如果标志不可用，回退到 FIFO 计数检查
            if (!wtm_flag) {
                uint16_t available = sensor_fifo_level();
                if (available < FIFO_WATERMARK_SAMPLES) break;
            }

            fifo_drain_count++;

            // Burst read from FIFO
            uint16_t read_samples = sensor_fifo_burst_read(
                (int16_t *)write_buf, FIFO_WATERMARK_SAMPLES);

            if (read_samples == 0) break;
            total_samples += read_samples;

            // 构建消息
            DataMsg msg;
            msg.buf = (int16_t *)write_buf;
            msg.samples = read_samples;

            // 交换写缓冲区 (参照 IIS3DWB 的缓冲区交换)
            volatile int16_t *tmp = read_buf;
            read_buf = write_buf;
            write_buf = tmp;

            // 发送到队列
            if (xQueueSend(xDataQueue, &msg, pdMS_TO_TICKS(5)) != pdPASS) {
                // 队列满，丢弃
            }
            taskYIELD();
        }

        // 定期打印状态 (参照 IIS3DWB 的 10 秒报告)
        if (millis() - last_report >= 5000) {
            last_report = millis();
            uint32_t total = interrupt_count + poll_count;
            float irq_pct = (total > 0) ? (100.0f * interrupt_count / total) : 0;
            Serial.printf("[SAMPLER] %lus | IRQ:%lu(%.1f%%) | poll:%lu | drain:%lu | total_samp:%lu | FIFO:%d\n",
                          millis() / 1000, interrupt_count, irq_pct,
                          poll_count, fifo_drain_count, total_samples,
                          sensor_fifo_level());
            Serial.flush();
        }
    }
}

// =====================================================
// web_task (Core 0) — 网络 + DSP 任务
// 参照 IIS3DWB 的 network_task:
//   xQueueReceive → 处理数据 → 网络发送
// =====================================================
void web_task(void *pvParameters) {
    // DSP 特征值缓冲区
    static float accel_x[SAMPLE_BUFFER_SIZE];
    static float accel_y[SAMPLE_BUFFER_SIZE];
    static float accel_z[SAMPLE_BUFFER_SIZE];
    static size_t sample_index = 0;

    unsigned long last_report_ms = millis();

    Serial.println("[WEB] Web task started on Core 0");

    while (1) {
        DataMsg msg;
        if (xQueueReceive(xDataQueue, &msg, pdMS_TO_TICKS(100)) == pdTRUE) {
            // 将 int16_t 原始数据转为 float (g)
            float sens = sensor_get_accel_sensitivity(g_config.accel_fs);
            for (uint16_t i = 0; i < msg.samples && sample_index < SAMPLE_BUFFER_SIZE; i++) {
                accel_x[sample_index] = msg.buf[i * 3 + 0] / sens;
                accel_y[sample_index] = msg.buf[i * 3 + 1] / sens;
                accel_z[sample_index] = msg.buf[i * 3 + 2] / sens;
                sample_index++;
            }

            // 采满一帧后计算 DSP 特征
            if (sample_index >= SAMPLE_BUFFER_SIZE) {
                sample_index = 0;

                float vx, vy, vz, kx, ky, kz;
                dsp_compute_features(accel_x, accel_y, accel_z,
                                   SAMPLE_BUFFER_SIZE, SAMPLE_RATE,
                                   &vx, &vy, &vz, &kx, &ky, &kz);

                uint8_t alarm = dsp_evaluate_alarm(vx, vy, vz, kx, ky, kz,
                                                 g_config.velocity_threshold,
                                                 g_config.kurtosis_threshold);

                // WebSocket 广播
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
                websocket_broadcast_feature(&report);

                // 每分钟写 CSV
                unsigned long now = millis();
                if (now - last_report_ms >= (REPORT_INTERVAL_SEC * 1000)) {
                    last_report_ms = now;

                    CSVDataRow row;
                    storage_get_timestamp(row.timestamp);
                    row.x_velocity = vx;
                    row.x_kurtosis = kx;
                    row.y_velocity = vy;
                    row.y_kurtosis = ky;
                    row.z_velocity = vz;
                    row.z_kurtosis = kz;
                    row.alarm_status = alarm;
                    storage_write_csv_row(&row);
                }
            }
        }

        // WiFi 重连
        if (WiFi.getMode() == WIFI_STA && WiFi.status() != WL_CONNECTED) {
            static unsigned long last_reconnect = 0;
            if (millis() - last_reconnect > 30000) {
                WiFi.reconnect();
                last_reconnect = millis();
            }
        }

        // 定期心跳
        static unsigned long last_heartbeat = 0;
        if (millis() - last_heartbeat > 5000) {
            last_heartbeat = millis();
            float ax, ay, az;
            sensor_read_accel(&ax, &ay, &az);
            String ip = wifi_get_ip();
            const char *wifi_mode = (WiFi.getMode() == WIFI_STA) ? "STA" : "AP";
            int rssi = (WiFi.getMode() == WIFI_STA) ? WiFi.RSSI() : 0;
            Serial.printf("[WEB] samples=%d | total=%lu | WiFi=%s IP=%s RSSI=%d | Accel: X=%.3f Y=%.3f Z=%.3f | heap=%u\n",
                          sample_index, total_samples, wifi_mode, ip.c_str(), rssi,
                          ax, ay, az, ESP.getFreeHeap());
        }

        esp_task_wdt_reset();
        vTaskDelay(1);
    }
}

// =====================================================
// setup — 初始化所有模块，创建 FreeRTOS 任务
// =====================================================
void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("\n=== ESP32-S3 Vibration Monitor v3.0 ===");
    Serial.println("=== FIFO + FreeRTOS Dual-Task ===");

    esp_task_wdt_deinit();

    // Step 1: Config
    Serial.println("[1] config_init...");
    config_init();
    Serial.println("[1] DONE");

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

    // Step 5: Network
    Serial.println("[5] network_init...");
    bool is_sta_mode = network_init();
    Serial.printf("[5] DONE (sta=%d)\n", is_sta_mode);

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

    // INT1 引脚配置 — FIFO 水位中断
    pinMode(PIN_INT1, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(PIN_INT1), on_fifo_wtm_interrupt, RISING);

    // 创建任务 (参照 IIS3DWB 的 xTaskCreatePinnedToCore)
    xTaskCreatePinnedToCore(
        sampler_task,        // 任务函数
        "sampler_task",      // 名称
        4096,                // 栈大小
        NULL,                // 参数
        15,                  // 优先级 (高，参照 IIS3DWB)
        &sampler_task_handle,// 句柄
        1                    // Core 1
    );

    xTaskCreatePinnedToCore(
        web_task,            // 任务函数
        "web_task",          // 名称
        8192,                // 栈大小 (Web + DSP 需要更多)
        NULL,                // 参数
        10,                  // 优先级 (低于采样)
        &web_task_handle,    // 句柄
        0                    // Core 0
    );

    Serial.println("[8] Tasks created");

    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);

    Serial.println("=== System Ready ===");
    Serial.printf("IP: %s\n", wifi_get_ip().c_str());
    Serial.printf("FIFO watermark: %d samples (%d bytes)\n",
                  FIFO_WATERMARK_SAMPLES, FIFO_WATERMARK_BYTES);
    Serial.flush();
}

// =====================================================
// loop — 空闲即可，所有工作由 FreeRTOS 任务完成
// 参照 IIS3DWB: loop() 只处理定时唤醒和深度睡眠
// =====================================================
void loop() {
    // FreeRTOS 任务已接管所有工作
    // loop() 保持空闲，让出 CPU 给 FreeRTOS 调度器
    vTaskDelay(pdMS_TO_TICKS(1000));
}
