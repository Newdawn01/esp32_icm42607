#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_heap_caps.h>
#include "device_defines.h"
#include "config_manager.h"
#include "sampler.h"
#include "network_service.h"
#include "storage_manager.h"
#include "EdgeDSP.h"

RTC_DATA_ATTR uint32_t global_seq_num = 0;

void IRAM_ATTR onSensorInterrupt();
void sampler_task(void *pvParameters);
void network_task(void *pvParameters);
void serial_config_task(void *pvParameters);

// 双缓冲区：消除数据竞争（专家模式专用）
int16_t raw_data_buf_a[FFT_SIZE];
int16_t raw_data_buf_b[FFT_SIZE];
volatile int16_t *write_buf = raw_data_buf_a;
volatile int16_t *read_buf  = raw_data_buf_b;
volatile bool data_ready = false;

// ----------------------------------------------------
// 双模架构：全局状态变量
// ----------------------------------------------------
// expert_mode 在 device_defines.h 里声明了 extern，这里定义
// true = 专家模式（狂发波形），false = 巡检模式（本地算特征）
bool expert_mode = false;

// 巡检模式下，sampler_task 算完特征后置 true，通知 network_task 发短包
volatile bool feature_ready = false;
// 巡检模式下的特征短包（sampler_task 填写，network_task 读取发送）
FeatureDataPacket feature_pkt;

TaskHandle_t sampler_task_handle = NULL;
TaskHandle_t network_task_handle = NULL;

uint32_t send_success_count = 0;
uint32_t send_fail_count = 0;

// ----------------------------------------------------
// 巡检模式：PSRAM 积攒时长（秒）
// ----------------------------------------------------
// 3 秒的振动数据足够算出稳定的 RMS 和峭度，
// 又不会让 PSRAM 缓存太大导致内存紧张
#define EDGE_ACCUM_SECONDS 3

void IRAM_ATTR onSensorInterrupt() {
    BaseType_t high_task_awoken = pdFALSE;
    vTaskNotifyGiveFromISR(sampler_task_handle, &high_task_awoken);
    if (high_task_awoken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

void sampler_task(void *pvParameters) {
    uint32_t interrupt_count = 0;
    uint32_t gpio_poll_count = 0;
    uint32_t drain_count = 0;
    uint32_t last_report_time = millis();

    // ------------------------------------------------
    // 巡检模式专用：PSRAM 大数组 & 累积索引
    // ------------------------------------------------
    // 为什么一定要放在 PSRAM 里？
    // ESP32-S3 的内部 SRAM 只有约 520KB，
    // 而 3 秒的三轴数据 @26667Hz 需要：
    //   26667 × 3秒 × 3轴 × 2字节 ≈ 480KB
    // 几乎把内部 RAM 吃光了！其他任务（WiFi、UDP）就没内存了。
    // PSRAM（外部 SPI RAM）通常有 2~8MB，空间充裕，
    // 虽然访问速度比内部 SRAM 慢一点，但存原始数据绰绰有余。
    // 就像"大仓库 vs 小柜台"——小柜台取货快但放不下，
    // 大仓库虽然走两步，但能囤货。
    int16_t *psram_accum_buf = NULL;   // 指向 PSRAM 大数组的指针
    size_t   psram_accum_idx = 0;      // 当前已累积了多少个 int16_t
    size_t   psram_accum_target = 0;   // 目标累积量（3秒的 int16_t 个数）

    // 首次启动清空FIFO残留
    uint8_t fifo_status1 = readRegister(0x3A);
    if (fifo_status1 > 0) {
        uint16_t chunk_size = (currentConfig.axis_mode == 3) ? 128 : 256;
        read_sensor_fifo_burst((int16_t*)write_buf, chunk_size, currentConfig.axis_mode);
        volatile uint8_t clear_int = readRegister(0x3E);
    }

    while(1) {
        bool from_interrupt = (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50)) == pdTRUE);

        if (from_interrupt) {
            interrupt_count++;
        } else {
            gpio_poll_count++;
        }

        // Drain Loop：排空FIFO
        while (digitalRead(INT1_PIN) == HIGH) {
            drain_count++;
            uint16_t chunk_size = (currentConfig.axis_mode == 3) ? 128 : 256;

            // 先读到 write_buf 临时缓冲区（不管什么模式都需要）
            read_sensor_fifo_burst((int16_t*)write_buf, chunk_size, currentConfig.axis_mode);
            volatile uint8_t clear_int = readRegister(0x3E);

            // ==============================================
            //  状态机：根据 expert_mode 决定数据去向
            // ==============================================
            if (expert_mode) {
                // ------------------------------------------
                //  专家模式：保持原有逻辑，立刻发波形
                // ------------------------------------------
                // 就像"直播"——数据来了就发，一帧都不攒
                read_buf = write_buf;
                write_buf = (write_buf == raw_data_buf_a) ? raw_data_buf_b : raw_data_buf_a;

                data_ready = true;
                xTaskNotifyGive(network_task_handle);

            } else {
                // ------------------------------------------
                //  巡检模式：攒数据，不急着发！
                // ------------------------------------------
                // 就像"录像"——先存着，攒够 3 秒再一起分析

                // 懒加载：第一次进巡检模式时才申请 PSRAM
                if (psram_accum_buf == NULL) {
                    // 计算目标累积量：
                    // 采样率 × 秒数 × 轴数 = 总 int16_t 个数
                    psram_accum_target = (size_t)currentConfig.sample_rate
                                       * EDGE_ACCUM_SECONDS
                                       * currentConfig.axis_mode;

                    size_t alloc_bytes = psram_accum_target * sizeof(int16_t);

                    // 🚨 核心操作：在 PSRAM 中分配大数组
                    // heap_caps_malloc 是 ESP-IDF 的内存分配函数，
                    // MALLOC_CAP_SPIRAM 表示"请给我 PSRAM 的内存"。
                    // 如果 PSRAM 没开或空间不足，会返回 NULL。
                    psram_accum_buf = (int16_t*)heap_caps_malloc(
                        alloc_bytes, MALLOC_CAP_SPIRAM);

                    // 🚨 异常处理：PSRAM 分配失败的降级策略
                    if (psram_accum_buf == NULL) {
                        Serial.printf("[SAMPLER] ❌ PSRAM 分配失败! "
                                      "需要 %u 字节，尝试内部 RAM...\n", alloc_bytes);

                        // 退而求其次：试试内部 RAM（大概率也不够，但试试）
                        psram_accum_buf = (int16_t*)malloc(alloc_bytes);

                        if (psram_accum_buf == NULL) {
                            // 彻底没辙了！内部 RAM 也不够，
                            // 只能紧急切换回专家模式保命——
                            // 至少还能发波形，不能让设备变砖！
                            Serial.println("[SAMPLER] ❌ 内部 RAM 也不够! "
                                           "紧急降级为专家模式!");
                            expert_mode = true;
                            continue;
                        }
                    }

                    psram_accum_idx = 0;
                    Serial.printf("[SAMPLER] ✅ PSRAM 缓存就绪! "
                                  "目标: %u 个 int16_t (%u 字节), "
                                  "约 %d 秒数据\n",
                                  psram_accum_target, alloc_bytes,
                                  EDGE_ACCUM_SECONDS);
                }

                // 计算这一批 FIFO 数据有多少个 int16_t
                // chunk_size 是采样点数，乘以轴数 = int16_t 个数
                // 比如三轴模式读 128 个点，每个点 3 个 int16_t (X,Y,Z)
                uint16_t sample_count = chunk_size * currentConfig.axis_mode;

                // 把临时缓冲区的数据追加到 PSRAM 大数组里
                // 就像往水桶里倒水——每次倒一瓢，满了再处理
                if (psram_accum_idx + sample_count <= psram_accum_target) {
                    // 还有空间，直接追加
                    memcpy(&psram_accum_buf[psram_accum_idx],
                           (const int16_t*)write_buf,
                           sample_count * sizeof(int16_t));
                    psram_accum_idx += sample_count;
                } else {
                    // 空间不够了（最后一批可能超出目标），
                    // 只拷贝能放下的部分，超出的丢弃
                    size_t remaining = psram_accum_target - psram_accum_idx;
                    if (remaining > 0) {
                        memcpy(&psram_accum_buf[psram_accum_idx],
                               (const int16_t*)write_buf,
                               remaining * sizeof(int16_t));
                    }
                    psram_accum_idx = psram_accum_target;
                }

                // 检查：PSRAM 缓存是否攒够了 3 秒？
                if (psram_accum_idx >= psram_accum_target) {

                    // =======================================
                    //  积攒完成！开始边缘计算
                    // =======================================

                    float rms_val, peak_val, pk_pk_val, kurtosis_val;
                    float sensitivity = EdgeDSP::get_sensitivity(currentConfig.range);

                    if (currentConfig.axis_mode == 3) {
                        // 三轴模式：提取 Z 轴数据来算特征
                        //
                        // 为什么只算 Z 轴？
                        // 三轴数据是交错排列的：X0,Y0,Z0, X1,Y1,Z1, ...
                        // 不能把 XYZ 混在一起算 RMS（物理意义不对）。
                        // Z 轴（垂直方向）通常是振动最敏感的方向，
                        // 所以提取 Z 轴单独计算。
                        //
                        // 提取方法：原地覆盖！
                        // 把 Z 轴数据"挤"到数组前面，后面的空间不要了。
                        // 因为算完特征后整个缓存都要清零重用，
                        // 所以覆盖原始数据完全没问题。
                        size_t num_samples = psram_accum_idx / 3;
                        for (size_t i = 0; i < num_samples; i++) {
                            // Z 轴在每组的第 3 个位置（索引 2）
                            // 就像从一摞三明治里只拿中间那片肉
                            psram_accum_buf[i] = psram_accum_buf[i * 3 + 2];
                        }
                        EdgeDSP::compute_features(
                            psram_accum_buf, num_samples,
                            sensitivity, rms_val, peak_val, pk_pk_val, kurtosis_val);
                    } else {
                        // 单轴模式：数据本身就是 Z 轴，直接算
                        EdgeDSP::compute_features(
                            psram_accum_buf, psram_accum_idx,
                            sensitivity, rms_val, peak_val, pk_pk_val, kurtosis_val);
                    }

                    // 填充特征短包
                    feature_pkt.header      = 0x5549A54D;
                    feature_pkt.length      = sizeof(FeaturePayload);
                    feature_pkt.cmd         = 0x10;
                    feature_pkt.address     = currentConfig.addressCode;
                    feature_pkt.seq_num     = global_seq_num++;
                    feature_pkt.packet_type = PACKET_TYPE_FEATURE;
                    feature_pkt.sample_rate = currentConfig.sample_rate;
                    feature_pkt.axis_mode   = currentConfig.axis_mode;
                    feature_pkt.battery     = 100;
                    feature_pkt.reserved    = 0;
                    feature_pkt.payload.rms          = rms_val;
                    feature_pkt.payload.peak         = peak_val;
                    feature_pkt.payload.pk_pk        = pk_pk_val;
                    feature_pkt.payload.kurtosis     = kurtosis_val;
                    feature_pkt.payload.battery_level = 100;
                    // 🚨 报警判断
                    uint8_t alarm_st = ALARM_STATUS_NORMAL;
                    if (rms_val > currentConfig.rms_threshold) alarm_st = ALARM_STATUS_RMS_WARN;
                    if (kurtosis_val > currentConfig.kurtosis_threshold) {
                        alarm_st = (alarm_st == ALARM_STATUS_RMS_WARN) ? ALARM_STATUS_CRITICAL : ALARM_STATUS_KURT_WARN;
                    }
                    feature_pkt.payload.alarm_status = alarm_st;
                    feature_pkt.tail        = 0xA5A5;

                    // 通知 network_task：特征短包已就绪，请发送！
                    feature_ready = true;
                    xTaskNotifyGive(network_task_handle);

                    // � 归零！准备下一个 3 秒周期的积攒
                    // 就像水桶倒完了，放回原位等下次接水
                    psram_accum_idx = 0;

                    Serial.printf("[EDGE] 特征计算完成 → RMS:%.4f g | "
                                  "Peak:%.4f g | Kurtosis:%.2f\n",
                                  rms_val, peak_val, kurtosis_val);
                }
            }
        }

        if (millis() - last_report_time >= 10000) {
            last_report_time = millis();
            uint32_t total = interrupt_count + gpio_poll_count;
            float irq_pct = (total > 0) ? (100.0f * interrupt_count / total) : 0;
            Serial.printf("[STATUS] %lus | IRQ:%lu(%.1f%%) | GPIO:%lu | drain:%lu | "
                          "send_ok:%lu | fail:%lu | mode:%s\n",
                        millis()/1000, interrupt_count, irq_pct, gpio_poll_count,
                        drain_count, send_success_count, send_fail_count,
                        expert_mode ? "EXPERT" : "EDGE");
        }
    }
}

void process_downlink_commands() {
    int packetSize = udp_receiver.parsePacket();
    if (packetSize > 0) {
        uint8_t rx_buf[64] = {0};
        int len = udp_receiver.read(rx_buf, sizeof(rx_buf));

        if (len >= 16) {
            uint32_t header;
            memcpy(&header, rx_buf, 4);

            if (header == 0x4DA54955) {
                uint8_t cmd = rx_buf[6];

                if (cmd == 0x01) {
                    uint16_t mode, interval, time_len, heartbeat, threshold;
                    memcpy(&mode, rx_buf + 7, 2);
                    memcpy(&interval, rx_buf + 9, 2);
                    memcpy(&time_len, rx_buf + 11, 2);
                    memcpy(&heartbeat, rx_buf + 13, 2);
                    memcpy(&threshold, rx_buf + 15, 2);

                    currentConfig.work_mode = mode;
                    currentConfig.interval_m = interval;
                    currentConfig.time_len_s = time_len;
                    currentConfig.heartbeat_s = heartbeat;
                    saveConfig();

                    sendAckPacket(0x01, 0x00);
                    Serial.printf("[MAIN] ===============================\n");
                    Serial.printf("[MAIN] 收到模式切换指令!\n");
                    Serial.printf("[MAIN] 新模式: %s\n", mode == 1 ? "定时休眠" : "持续实时");
                    Serial.printf("[MAIN] 采集:%d秒 | 间隔:%d分 | 心跳:%d秒\n", time_len, interval, heartbeat);
                    Serial.printf("[MAIN] ===============================\n");
                }
                else if (cmd == 0x02) {
                    uint16_t range, odr;
                    memcpy(&range, rx_buf + 7, 2);
                    memcpy(&odr, rx_buf + 11, 2);

                    currentConfig.range = (uint8_t)range;
                    currentConfig.sample_rate = odr;
                    saveConfig();
                    set_sensor_range(currentConfig.range);
                    sendAckPacket(0x02, 0x00);
                    Serial.println("[MAIN] 收到新硬件参数，下次唤醒生效！");
                }
                else if (cmd == 0x03) {
                    uint8_t new_mode = rx_buf[7];
                    expert_mode = (new_mode != 0);
                    sendAckPacket(0x03, 0x00);
                    Serial.printf("[MAIN] DSP模式切换! expert_mode=%s\n",
                                  expert_mode ? "EXPERT(波形)" : "EDGE(特征)");
                }
            }
        }
    }
}

void network_task(void *pvParameters) {
    // 专家模式的原始波形长包
    IndustrialDataPacket packet;
    packet.header      = 0x5549A54D;
    packet.cmd         = 0x10;
    packet.address     = currentConfig.addressCode;
    packet.packet_type = PACKET_TYPE_RAW;
    packet.axis_mode   = currentConfig.axis_mode;
    packet.battery     = 100;
    packet.reserved    = 0;

    while(1) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10)) == pdTRUE) {

            // ==============================================
            //  优先级1：巡检模式的特征短包
            // ==============================================
            // feature_ready 由 sampler_task 置位，
            // 表示特征已算好，赶紧发出去！
            if (feature_ready) {
                feature_ready = false;

                int result = sendFeaturePacket(&feature_pkt);
                if (result >= 0) {
                    send_success_count++;
                } else {
                    send_fail_count++;
                    Serial.println("[NETWORK] 特征短包发送失败!");
                }
                continue;
            }

            // ==============================================
            //  优先级2：专家模式的原始波形长包
            // ==============================================
            if (!data_ready) continue;
            data_ready = false;

            static uint32_t last_send_time = 0;
            static uint32_t dynamic_interval_ms = 2;

            uint32_t now = millis();
            if (now - last_send_time < dynamic_interval_ms) {
                vTaskDelay(pdMS_TO_TICKS(dynamic_interval_ms - (now - last_send_time)));
            }

            packet.seq_num = global_seq_num++;
            packet.sample_rate = currentConfig.sample_rate;

            uint16_t chunk_size = (currentConfig.axis_mode == 3) ? 128 : 256;
            uint16_t bytes_per_point = (currentConfig.axis_mode == 3) ? 6 : 2;
            uint16_t data_bytes = chunk_size * bytes_per_point;

            packet.length = data_bytes;
            memcpy(packet.data, (const int16_t*)read_buf, data_bytes);
            uint16_t tail_val = 0xA5A5;
            memcpy((uint8_t*)packet.data + data_bytes, &tail_val, 2);

            int result = dispatch_data(&packet);

            if (result >= 0) {
                send_success_count++;
                last_send_time = millis();
                dynamic_interval_ms = (dynamic_interval_ms > 2) ? dynamic_interval_ms - 1 : 2;
            } else {
                send_fail_count++;
                last_send_time = millis();
                dynamic_interval_ms = (dynamic_interval_ms < 20) ? dynamic_interval_ms + 2 : 20;

                if (send_fail_count % 50 == 0 && send_fail_count > 100) {
                    Serial.printf("[WARN] 连续失败%d次，检查网络\n", send_fail_count);
                }
            }
        }
        process_downlink_commands();
    }
}

void serial_config_task(void *pvParameters) {
    while (1) {
        handleSerialConfig();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void setup() {
    Serial.begin(115200);
    Serial.println("\n\n===================================");
    Serial.printf("[MAIN] 节点苏醒 | 模式: %s | DSP: %s | 序号已继承至: %d\n",
                  currentConfig.work_mode == 0 ? "实时" : "定时",
                  expert_mode ? "EXPERT(波形)" : "EDGE(特征)",
                  global_seq_num);
    Serial.println("===================================");

    initConfig();
    init_storage_manager();

    Serial.println("[MAIN] 等待串口配置中 (2s)...");
    for (int i = 0; i < 200; i++) {
        handleSerialConfig();
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    initSensor();
    initsensor_iis3dwb(currentConfig.axis_mode);
    initNetwork();

    xTaskCreate(serial_config_task, "serial_cfg", 4096, NULL, 12, NULL);
    xTaskCreatePinnedToCore(network_task, "network_task", 8192, NULL, 10, &network_task_handle, 0);
    // sampler_task 栈增大到 8192：因为巡检模式下需要调用 EdgeDSP 计算函数
    xTaskCreatePinnedToCore(sampler_task, "sampler_task", 16384, NULL, 15, &sampler_task_handle, 1);

    pinMode(INT1_PIN, INPUT_PULLDOWN);
    attachInterrupt(digitalPinToInterrupt(INT1_PIN), onSensorInterrupt, RISING);
}

void loop() {
    static uint32_t boot_time = millis();

    if (currentConfig.work_mode == 1) {

        uint32_t active_time_ms = currentConfig.time_len_s * 1000;
        if (active_time_ms < 3000) active_time_ms = 3000;

        if (millis() - boot_time > active_time_ms) {
            Serial.printf("\n[POWER] 定时采集 %d 秒完成！\n", currentConfig.time_len_s);

            WiFi.disconnect(true);
            WiFi.mode(WIFI_OFF);
            Serial.println("[POWER] WiFi 射频已关闭");

            uint64_t interval_us = (uint64_t)currentConfig.interval_m * 60ULL * 1000000ULL;
            uint64_t worked_us   = (uint64_t)(millis() - boot_time) * 1000ULL;

            uint64_t sleep_time_us = 1000000ULL;
            if (interval_us > worked_us) {
                sleep_time_us = interval_us - worked_us;
            }

            esp_sleep_enable_timer_wakeup(sleep_time_us);

            Serial.flush();

            esp_deep_sleep_start();
        }
    }

    vTaskDelay(pdMS_TO_TICKS(100));
}
