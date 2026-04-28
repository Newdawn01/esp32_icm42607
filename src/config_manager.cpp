#include "config_manager.h"
#include <Arduino.h>
#include <Preferences.h>
#include <cstring>
#include <cstdlib>

static const char *TAG = "CONFIG";

Preferences preferences;
DeviceConfig currentConfig;

static char cmd_buffer[256];
static int cmd_buffer_idx = 0;

void initConfig(void) {
    preferences.begin("vib-config", false); 
    
    size_t cfg_len = preferences.getBytesLength("cfg");
    if (cfg_len == sizeof(DeviceConfig)) {
        preferences.getBytes("cfg", &currentConfig, sizeof(DeviceConfig));
        Serial.printf("[%s] 成功从 Flash 加载传感器配置\n", TAG);
    } else {
        if (cfg_len > 0) {
            Serial.printf("[%s] 警告: NVS 配置版本不匹配(大小变更)，将恢复出厂默认值\n", TAG);
        } else {
            Serial.printf("[%s] 未找到 NVS 配置，加载默认值\n", TAG);
        }
        
        memset(&currentConfig, 0, sizeof(DeviceConfig));

        strncpy(currentConfig.ssid, "CU_9sTS", 31);
        strncpy(currentConfig.password, "d26hzds9", 31);
        strncpy(currentConfig.targetIP, "192.168.1.196", 15);
        currentConfig.addressCode = 0;
        currentConfig.range = 2;
        currentConfig.sample_rate = 26667; 
        currentConfig.axis_mode = 3; 
        currentConfig.heartbeat_s = 60; 
        
        currentConfig.work_mode = 0;   // 默认【0:实时模式】，方便一烧录完直接看波形
        currentConfig.interval_m = 1;  // 若切为定时，默认 1分钟醒一次
        currentConfig.time_len_s = 5;  // 若切为定时，默认 每次采 5秒
        currentConfig.rms_threshold = 5.0f;       // RMS 报警阈值，默认 5.0g
        currentConfig.kurtosis_threshold = 6.0f;  // 峭度报警阈值，默认 6.0（正常=3.0）
    }
}

void saveConfig(void) {
    preferences.putBytes("cfg", &currentConfig, sizeof(DeviceConfig));
    Serial.printf("[%s] 配置已永久保存至 Flash\n", TAG);
}

void handleSerialConfig(void) {
    while (Serial.available() > 0) {
        char rx_byte = Serial.read();
        
        if (rx_byte == '\n' || rx_byte == '\r') {
            if (cmd_buffer_idx == 0) continue;
            
            cmd_buffer[cmd_buffer_idx] = '\0';
            cmd_buffer_idx = 0;
            
            char *cmd = cmd_buffer;
            while (*cmd == '\r' || *cmd == '\n' || *cmd == ' ') cmd++;
            
            Serial.printf("[%s] 收到命令: [%s]\n", TAG, cmd);

            if (strncmp(cmd, "SET:", 4) == 0) {
                char *payload = cmd + 4;
                char *p = payload; 
                
                char *ssid      = strsep(&p, ",");
                char *pass      = strsep(&p, ",");
                char *ip        = strsep(&p, ",");
                char *addr_str  = strsep(&p, ",");
                char *range_str = strsep(&p, ",");
                char *rate_str  = strsep(&p, ",");
                char *axis_str  = strsep(&p, ",");

                if (ssid && pass && ip && addr_str && range_str && rate_str && axis_str) {
                    currentConfig.sample_rate = (uint16_t)atoi(rate_str);
                    currentConfig.axis_mode   = (uint8_t)atoi(axis_str);
                    
                    strncpy(currentConfig.ssid, ssid, 31);
                    currentConfig.ssid[31] = '\0';
                    
                    strncpy(currentConfig.password, pass, 31);
                    currentConfig.password[31] = '\0';
                    
                    strncpy(currentConfig.targetIP, ip, 15);
                    currentConfig.targetIP[15] = '\0';
                    
                    currentConfig.addressCode = (uint8_t)atoi(addr_str);
                    currentConfig.range       = (uint8_t)atoi(range_str);

                    Serial.printf("[%s] 配置保存: SSID=%s, IP=%s, ADDR=%d, RANGE=%d, RATE=%d, AXIS_MODE=%d\n", 
                             TAG,
                             currentConfig.ssid, currentConfig.targetIP, 
                             currentConfig.addressCode, currentConfig.range,
                             currentConfig.sample_rate, currentConfig.axis_mode);
                    
                    saveConfig();
                    
                    Serial.println("SUCCESS");
                    Serial.printf("[%s] 已发送SUCCESS响应，即将重启...\n", TAG);
                    
                    delay(500);
                    ESP.restart();
                } else {
                    Serial.println("ERROR:PARSE_FAILED");
                }
            }
            else if (strcmp(cmd, "GET_INFO") == 0) {
                Serial.printf("INFO:%s,%s,%d,%d,%d,%d\n", 
                    currentConfig.ssid, currentConfig.targetIP, 
                    currentConfig.addressCode, currentConfig.range,
                    currentConfig.sample_rate, currentConfig.axis_mode);
            }
            else if (strcmp(cmd, "PING") == 0) {
                Serial.println("PONG");
            }
        } else {
            if (cmd_buffer_idx < sizeof(cmd_buffer) - 1) {
                cmd_buffer[cmd_buffer_idx++] = rx_byte;
            } else {
                cmd_buffer_idx = 0;
            }
        }
    }
}