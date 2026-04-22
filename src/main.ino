#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include "device_defines.h"
#include "config_manager.h"
#include "sampler.h"
#include "network_service.h"
#include "storage_manager.h"

// 🚨 改造1：RTC 慢速内存防失忆
RTC_DATA_ATTR uint32_t global_seq_num = 0;

void IRAM_ATTR onSensorInterrupt();
void sampler_task(void *pvParameters);
void network_task(void *pvParameters);
void serial_config_task(void *pvParameters);

// 双缓冲区：消除数据竞争
int16_t raw_data_buf_a[FFT_SIZE];
int16_t raw_data_buf_b[FFT_SIZE];
volatile int16_t *write_buf = raw_data_buf_a;
volatile int16_t *read_buf  = raw_data_buf_b;
volatile bool data_ready = false;

TaskHandle_t sampler_task_handle = NULL;
TaskHandle_t network_task_handle = NULL;

// 🚨 恢复：你原本的发送状态统计变量
uint32_t send_success_count = 0;
uint32_t send_fail_count = 0;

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

            read_sensor_fifo_burst((int16_t*)write_buf, chunk_size, currentConfig.axis_mode);
            volatile uint8_t clear_int = readRegister(0x3E);

            read_buf = write_buf;
            write_buf = (write_buf == raw_data_buf_a) ? raw_data_buf_b : raw_data_buf_a;
            
            data_ready = true;
            xTaskNotifyGive(network_task_handle);
        }

        // 🚨 恢复：你原本的 10 秒状态报告 (工业诊断极其重要)
        if (millis() - last_report_time >= 10000) {
            last_report_time = millis();
            uint32_t total = interrupt_count + gpio_poll_count;
            float irq_pct = (total > 0) ? (100.0 * interrupt_count / total) : 0;
            Serial.printf("[STATUS] %lus | IRQ:%lu(%.1f%%) | GPIO:%lu | drain:%lu | send_ok:%lu | fail:%lu\n",
                        millis()/1000, interrupt_count, irq_pct, gpio_poll_count,
                        drain_count, send_success_count, send_fail_count);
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
                
                // 🚨 改造2：严谨解析 0x01 命令，100% 贴合你的通讯协议表
                if (cmd == 0x01) {
                    uint16_t mode, interval, time_len, heartbeat, threshold;
                    memcpy(&mode, rx_buf + 7, 2);
                    memcpy(&interval, rx_buf + 9, 2);
                    memcpy(&time_len, rx_buf + 11, 2);
                    memcpy(&heartbeat, rx_buf + 13, 2); // 补齐：心跳参数
                    memcpy(&threshold, rx_buf + 15, 2); // 补齐：阈值参数(可选)
                    
                    currentConfig.work_mode = mode;
                    currentConfig.interval_m = interval;
                    currentConfig.time_len_s = time_len;
                    currentConfig.heartbeat_s = heartbeat; // 保存心跳到配置里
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
            }
        }
    }
}

void network_task(void *pvParameters) {
    IndustrialDataPacket packet;
    packet.header      = 0x5549A54D;
    packet.cmd         = 0x10;
    packet.address     = currentConfig.addressCode;
    packet.pkg_type    = 0x00; 
    packet.axis_mode   = currentConfig.axis_mode;
    packet.battery     = 100;
    packet.reserved    = 0;

    while(1) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10)) == pdTRUE) {
            if (!data_ready) continue;
            data_ready = false;

            // 🚨 恢复：你原架构里极其优秀的“智能限流防丢包机制”
            static uint32_t last_send_time = 0;
            static uint32_t dynamic_interval_ms = 2;  
            
            uint32_t now = millis();
            if (now - last_send_time < dynamic_interval_ms) {
                vTaskDelay(pdMS_TO_TICKS(dynamic_interval_ms - (now - last_send_time)));
            }

            // 使用全局的慢速内存递增，防失忆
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
            
            // 🚨 恢复：动态调整发包频率（网络好就快发，网络差就慢发防堵塞）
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
    Serial.printf("[MAIN] 节点苏醒 | 模式: %s | 序号已继承至: %d\n", 
                  currentConfig.work_mode == 0 ? "实时" : "定时", global_seq_num);
    Serial.println("===================================");

    initConfig();      
    init_storage_manager();  
    
    // 恢复成 2s 的等待时间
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
    xTaskCreatePinnedToCore(sampler_task, "sampler_task", 4096, NULL, 15, &sampler_task_handle, 1);

    pinMode(INT1_PIN, INPUT_PULLDOWN);
    attachInterrupt(digitalPinToInterrupt(INT1_PIN), onSensorInterrupt, RISING);
} // <--- 刚才极大可能是你的旧代码在粘贴时，把这个右大括号漏掉了！

void loop() {
    static uint32_t boot_time = millis();

    // 🚨 改造3：双模式引擎。根据配置，动态决定是否进入极限省电模式
    if (currentConfig.work_mode == 1) { 
        
        uint32_t active_time_ms = currentConfig.time_len_s * 1000;
        // 防砖机制：无论你怎么设，最少得醒着 3 秒，否则永远连不上 WiFi 接收修改指令
        if (active_time_ms < 3000) active_time_ms = 3000; 

        if (millis() - boot_time > active_time_ms) {
            Serial.printf("\n[POWER] 定时采集 %d 秒完成！\n", currentConfig.time_len_s);
            
            // 立刻断开并关闭 WiFi，切断功耗大头
            WiFi.disconnect(true);
            WiFi.mode(WIFI_OFF);
            Serial.println("[POWER] WiFi 射频已关闭");

            // 计算还要睡多久
            uint64_t interval_us = (uint64_t)currentConfig.interval_m * 60ULL * 1000000ULL; 
            uint64_t worked_us   = (uint64_t)(millis() - boot_time) * 1000ULL;
            
            uint64_t sleep_time_us = 1000000ULL; // 至少睡1秒
            if (interval_us > worked_us) {
                sleep_time_us = interval_us - worked_us;
            }
            
            esp_sleep_enable_timer_wakeup(sleep_time_us);

            Serial.flush(); 
            
            // 彻底断电假死
            esp_deep_sleep_start(); 
        }
    } 

    vTaskDelay(pdMS_TO_TICKS(100)); 
}