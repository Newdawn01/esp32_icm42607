/**
 * @file config_manager.cpp
 * @brief 配置管理模块实现
 * @version 2.0
 */

#include "config_manager.h"
#include <Preferences.h>
#include <Arduino.h>

#ifndef DEVICE_ADMIN_PASSWORD
#define DEVICE_ADMIN_PASSWORD 0U
#endif

static_assert(DEVICE_ADMIN_PASSWORD == 0U ||
              (DEVICE_ADMIN_PASSWORD >= 100000U && DEVICE_ADMIN_PASSWORD <= 999999U),
              "DEVICE_ADMIN_PASSWORD must be a six-digit private build value or 0");

static const char *TAG = "CONFIG";
static Preferences preferences;

// 全局配置变量
DeviceConfig g_config;

// 默认配置初始化函数
static void init_default_config(DeviceConfig* cfg) {
    memset(cfg, 0, sizeof(DeviceConfig));
    cfg->device_address = 0;
    cfg->accel_fs = ACCEL_FS_16G;
    cfg->gyro_fs = GYRO_FS_2000DPS;
    cfg->accel_odr = ACCEL_ODR_800HZ;
    cfg->gyro_odr = GYRO_ODR_800HZ;
    cfg->axis_mode = 3;             // 三轴模式
    cfg->sample_duration_sec = 2;   // 每次采样 2 秒
    // Validation default: keep the fast cycle until static stability and
    // power measurements are accepted; production can later use 60 seconds.
    cfg->sample_interval_sec = 12;
    cfg->velocity_threshold = 5.0f; // 速度阈值 5 mm/s
    cfg->kurtosis_threshold = 6.0f; // 峭度阈值 6.0
    // No shared password is embedded in the firmware. Provision a private
    // six-digit value with -DDEVICE_ADMIN_PASSWORD for production builds.
    cfg->admin_password = DEVICE_ADMIN_PASSWORD;
    cfg->time_valid = false;
}

void config_init(void) {
    preferences.begin("vibe-config", false);

    size_t cfg_len = preferences.getBytesLength("cfg");

    if (cfg_len == sizeof(DeviceConfig)) {
        // 配置存在，加载
        preferences.getBytes("cfg", &g_config, sizeof(DeviceConfig));
        Serial.printf("[%s] 从 NVS 加载配置成功\n", TAG);
    } else {
        // 配置不存在或版本不匹配，使用默认值
        Serial.printf("[%s] 使用默认配置\n", TAG);
        init_default_config(&g_config);
        config_save();
    }

    config_print();
}

void config_save(void) {
    preferences.putBytes("cfg", &g_config, sizeof(DeviceConfig));
    Serial.printf("[%s] 配置已保存到 NVS\n", TAG);
}

void config_reset(void) {
    init_default_config(&g_config);
    config_save();
    Serial.printf("[%s] 已恢复出厂默认配置\n", TAG);
}

void config_print(void) {
    Serial.println("========================================");
    Serial.println("设备配置信息:");
    Serial.printf("  设备地址: %d\n", g_config.device_address);
    Serial.printf("  WiFi SSID: %s\n", g_config.ssid);
    Serial.printf("  加速度计量程: %s\n",
        g_config.accel_fs == ACCEL_FS_2G ? "±2g" :
        g_config.accel_fs == ACCEL_FS_4G ? "±4g" :
        g_config.accel_fs == ACCEL_FS_8G ? "±8g" : "±16g");
    Serial.printf("  陀螺仪量程: %s\n",
        g_config.gyro_fs == GYRO_FS_250DPS ? "±250dps" :
        g_config.gyro_fs == GYRO_FS_500DPS ? "±500dps" :
        g_config.gyro_fs == GYRO_FS_1000DPS ? "±1000dps" : "±2000dps");
    Serial.printf("  加速度计 ODR: 0x%02X\n", g_config.accel_odr);
    Serial.printf("  陀螺仪 ODR: 0x%02X\n", g_config.gyro_odr);
    Serial.printf("  轴模式: %s\n", g_config.axis_mode == 3 ? "三轴" : "单轴");
    Serial.printf("  采样时长: %d 秒\n", g_config.sample_duration_sec);
    Serial.printf("  采样间隔: %d 秒\n", g_config.sample_interval_sec);
    Serial.printf("  速度阈值: %.2f mm/s\n", g_config.velocity_threshold);
    Serial.printf("  峭度阈值: %.2f\n", g_config.kurtosis_threshold);
    Serial.printf("  时间同步: %s\n", g_config.time_valid ? "有效" : "无效");
    Serial.println("========================================");
}
