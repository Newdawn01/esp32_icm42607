/**
 * @file time_sync.cpp
 * @brief 时间同步模块实现
 * @version 2.0
 */

#include "time_sync.h"
#include "config_manager.h"
#include <Arduino.h>
#include <time.h>
#include <esp_sntp.h>
#include <WiFi.h>

static const char *TAG = "TIME";

// 时间有效性标志
static bool s_time_valid = false;

// =====================================================
// 公共接口实现
// =====================================================

void time_sync_init(void) {
    // 设置时区 (中国标准时间 CST-8)
    setenv("TZ", "CST-8", 1);
    tzset();

    s_time_valid = false;
    Serial.printf("[%s] 时间同步模块初始化完成 (时区: CST-8)\n", TAG);
}

bool time_sync_ntp(void) {
    if (WiFi.status() != WL_CONNECTED) {
        Serial.printf("[%s] WiFi 未连接，无法 NTP 同步\n", TAG);
        return false;
    }

    Serial.printf("[%s] 开始 NTP 同步...\n", TAG);

    // 配置 NTP 服务器
    configTime(8 * 3600, 0, NTP_SERVER_1, NTP_SERVER_2, NTP_SERVER_3);

    // 等待同步
    int retry = 0;
    const int max_retry = 10;

    while (retry < max_retry) {
        struct tm timeinfo;
        if (getLocalTime(&timeinfo)) {
            s_time_valid = true;
            g_config.time_valid = true;
            config_save();  // 持久化 time_valid 标志

            char time_str[32];
            strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &timeinfo);
            Serial.printf("[%s] NTP 同步成功: %s\n", TAG, time_str);
            return true;
        }

        delay(500);
        retry++;
    }

    Serial.printf("[%s] NTP 同步超时\n", TAG);
    return false;
}

void time_inject_from_websocket(uint32_t epoch_time) {
    // 合理性验证：2024-01-01 ~ 2035-12-31
    if (epoch_time < 1704067200UL || epoch_time > 2051222400UL) {
        Serial.printf("[%s] WebSocket 时间注入被拒绝: %lu (超出合理范围)\n", TAG, epoch_time);
        return;
    }

    struct timeval tv;
    tv.tv_sec = epoch_time;
    tv.tv_usec = 0;
    settimeofday(&tv, NULL);

    s_time_valid = true;
    g_config.time_valid = true;
    config_save();  // 持久化

    struct tm timeinfo;
    if (getLocalTime(&timeinfo)) {
        char time_str[32];
        strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &timeinfo);
        Serial.printf("[%s] WebSocket 时间注入成功: %s\n", TAG, time_str);
    }
}

bool time_is_valid(void) {
    return s_time_valid;
}

uint32_t time_get_epoch(void) {
    time_t now;
    time(&now);
    return (uint32_t)now;
}

void time_get_formatted(char *buffer, const char *format) {
    struct tm timeinfo;
    if (s_time_valid && getLocalTime(&timeinfo)) {
        strftime(buffer, 32, format, &timeinfo);
    } else {
        // 时间无效，返回 1970
        strcpy(buffer, "1970-01-01 00:00:00");
    }
}

void time_set_timezone(const char *timezone) {
    setenv("TZ", timezone, 1);
    tzset();
    Serial.printf("[%s] 时区已设置: %s\n", TAG, timezone);
}

void time_mark_invalid(void) {
    s_time_valid = false;
    g_config.time_valid = false;
    Serial.printf("[%s] 时间已标记为无效\n", TAG);
}
