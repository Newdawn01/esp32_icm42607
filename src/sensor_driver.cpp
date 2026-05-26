/**
 * @file sensor_driver.cpp
 * @brief ICM-42607-P 传感器驱动实现
 * @version 2.0
 */

#include "sensor_driver.h"
#include "config_manager.h"
#include <SPI.h>
#include <Arduino.h>

static const char *TAG = "SENSOR";

// SPI 实例
static SPIClass spi(VSPI);

// 传感器状态
static bool sensor_initialized = false;
static float accel_sensitivity = 2048.0f;   // LSB/g for ±16g
static float gyro_sensitivity = 16.4f;       // LSB/dps for ±2000dps

// =====================================================
// SPI 读写函数
// =====================================================
static void spi_write_reg(uint8_t reg, uint8_t value) {
    digitalWrite(PIN_SPI_CS, LOW);
    spi.transfer(reg);
    spi.transfer(value);
    digitalWrite(PIN_SPI_CS, HIGH);
}

static uint8_t spi_read_reg(uint8_t reg) {
    digitalWrite(PIN_SPI_CS, LOW);
    spi.transfer(reg | 0x80);  // 读操作，最高位置1
    uint8_t value = spi.transfer(0x00);
    digitalWrite(PIN_SPI_CS, HIGH);
    return value;
}

static void spi_read_burst(uint8_t reg, uint8_t *buffer, size_t len) {
    digitalWrite(PIN_SPI_CS, LOW);
    spi.transfer(reg | 0x80);
    for (size_t i = 0; i < len; i++) {
        buffer[i] = spi.transfer(0x00);
    }
    digitalWrite(PIN_SPI_CS, HIGH);
}

// =====================================================
// 公共接口实现
// =====================================================

bool sensor_init(void) {
    // 初始化 SPI
    pinMode(PIN_SPI_CS, OUTPUT);
    digitalWrite(PIN_SPI_CS, HIGH);

    spi.begin(PIN_SPI_SCK, PIN_SPI_MISO, PIN_SPI_MOSI, PIN_SPI_CS);
    spi.setFrequency(24000000);  // 24 MHz
    spi.setDataMode(SPI_MODE0);

    delay(50);  // 等待传感器上电

    // 检查 WHO_AM_I
    uint8_t who_am_i = spi_read_reg(ICM42607_REG_WHO_AM_I);
    if (who_am_i != ICM42607_WHO_AM_I_VALUE) {
        Serial.printf("[%s] WHO_AM_I 错误: 0x%02X (期望 0x%02X)\n",
                      TAG, who_am_i, ICM42607_WHO_AM_I_VALUE);
        return false;
    }

    Serial.printf("[%s] ICM-42607-P 检测成功 (WHO_AM_I = 0x%02X)\n", TAG, who_am_i);

    // 软复位
    spi_write_reg(ICM42607_REG_DEVICE_CONFIG, 0x01);
    delay(10);

    // 配置电源管理：启用加速度计和陀螺仪
    // PWR_MGMT0 (0x1F):
    // Bit[7]: ACCEL_LP_CLK_SEL = 0 (Wake Up oscillator)
    // Bit[6:5]: Reserved
    // Bit[4]: IDLE = 0
    // Bit[3:2]: GYRO_MODE = 11 (Low Noise Mode)
    // Bit[1:0]: ACCEL_MODE = 11 (Low Noise Mode)
    spi_write_reg(ICM42607_REG_PWR_MGMT0, 0x0F);
    delay(50);  // 等待传感器稳定

    // 应用配置
    sensor_configure(g_config.accel_fs, g_config.gyro_fs,
                     g_config.accel_odr, g_config.gyro_odr);

    sensor_initialized = true;
    Serial.printf("[%s] 传感器初始化完成\n", TAG);

    return true;
}

void sensor_configure(uint8_t accel_fs, uint8_t gyro_fs,
                      uint8_t accel_odr, uint8_t gyro_odr) {
    // 配置陀螺仪
    // GYRO_CONFIG0 (0x20):
    // Bit[7]: Reserved
    // Bit[6:5]: GYRO_UI_FS_SEL
    // Bit[4]: Reserved
    // Bit[3:0]: GYRO_ODR
    uint8_t gyro_config = (gyro_fs << 5) | gyro_odr;
    spi_write_reg(ICM42607_REG_GYRO_CONFIG0, gyro_config);

    // 配置加速度计
    // ACCEL_CONFIG0 (0x21):
    // Bit[7]: Reserved
    // Bit[6:5]: ACCEL_UI_FS_SEL
    // Bit[4]: Reserved
    // Bit[3:0]: ACCEL_ODR
    uint8_t accel_config = (accel_fs << 5) | accel_odr;
    spi_write_reg(ICM42607_REG_ACCEL_CONFIG0, accel_config);

    // 更新灵敏度
    accel_sensitivity = sensor_get_accel_sensitivity(accel_fs);
    gyro_sensitivity = sensor_get_gyro_sensitivity(gyro_fs);

    Serial.printf("[%s] 传感器配置: Accel_FS=0x%02X, Gyro_FS=0x%02X, Accel_ODR=0x%02X, Gyro_ODR=0x%02X\n",
                  TAG, accel_fs, gyro_fs, accel_odr, gyro_odr);
}

void sensor_read_accel(float *x, float *y, float *z) {
    uint8_t buffer[6];
    spi_read_burst(ICM42607_REG_ACCEL_DATA_X1, buffer, 6);

    int16_t raw_x = (buffer[0] << 8) | buffer[1];
    int16_t raw_y = (buffer[2] << 8) | buffer[3];
    int16_t raw_z = (buffer[4] << 8) | buffer[5];

    *x = raw_x / accel_sensitivity;
    *y = raw_y / accel_sensitivity;
    *z = raw_z / accel_sensitivity;
}

void sensor_read_gyro(float *x, float *y, float *z) {
    uint8_t buffer[6];
    spi_read_burst(ICM42607_REG_GYRO_DATA_X1, buffer, 6);

    int16_t raw_x = (buffer[0] << 8) | buffer[1];
    int16_t raw_y = (buffer[2] << 8) | buffer[3];
    int16_t raw_z = (buffer[4] << 8) | buffer[5];

    *x = raw_x / gyro_sensitivity;
    *y = raw_y / gyro_sensitivity;
    *z = raw_z / gyro_sensitivity;
}

float sensor_read_temp(void) {
    uint8_t buffer[2];
    spi_read_burst(ICM42607_REG_TEMP_DATA1, buffer, 2);

    int16_t raw_temp = (buffer[0] << 8) | buffer[1];
    // 温度灵敏度: 126.9 LSB/°C, 25°C 时输出为 0
    return (raw_temp / 126.9f) + 25.0f;
}

bool sensor_data_ready(void) {
    // 检查 INT_STATUS 寄存器的 UI_DATA_RDY_INT 位
    uint8_t int_status = spi_read_reg(ICM42607_REG_INT_STATUS);
    return (int_status & 0x01) != 0;
}

void sensor_enter_low_power(void) {
    // 设置加速度计为低功耗模式
    // PWR_MGMT0: ACCEL_MODE = 10 (LP Mode), GYRO_MODE = 00 (Off)
    spi_write_reg(ICM42607_REG_PWR_MGMT0, 0x02);
}

void sensor_wakeup(void) {
    // 恢复正常模式
    spi_write_reg(ICM42607_REG_PWR_MGMT0, 0x0F);
    delay(50);
}

bool sensor_self_test(void) {
    // 简单的自检：读取加速度计数据，检查是否在合理范围内
    float x, y, z;
    sensor_read_accel(&x, &y, &z);

    // 静止状态下，Z轴应该接近 1g，X/Y 轴接近 0
    bool z_ok = (z > 0.5f && z < 1.5f);
    bool xy_ok = (fabsf(x) < 0.5f && fabsf(y) < 0.5f);

    if (z_ok && xy_ok) {
        Serial.printf("[%s] 自检通过: X=%.3f, Y=%.3f, Z=%.3f g\n", TAG, x, y, z);
        return true;
    } else {
        Serial.printf("[%s] 自检失败: X=%.3f, Y=%.3f, Z=%.3f g\n", TAG, x, y, z);
        return false;
    }
}

float sensor_get_accel_sensitivity(uint8_t fs) {
    switch (fs) {
        case ACCEL_FS_2G:  return 16384.0f;
        case ACCEL_FS_4G:  return 8192.0f;
        case ACCEL_FS_8G:  return 4096.0f;
        case ACCEL_FS_16G: return 2048.0f;
        default:           return 2048.0f;
    }
}

float sensor_get_gyro_sensitivity(uint8_t fs) {
    switch (fs) {
        case GYRO_FS_250DPS:  return 131.0f;
        case GYRO_FS_500DPS:  return 65.5f;
        case GYRO_FS_1000DPS: return 32.8f;
        case GYRO_FS_2000DPS: return 16.4f;
        default:              return 16.4f;
    }
}
