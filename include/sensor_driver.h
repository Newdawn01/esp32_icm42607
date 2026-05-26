/**
 * @file sensor_driver.h
 * @brief ICM-42607-P 传感器驱动头文件
 * @version 2.0
 */

#ifndef SENSOR_DRIVER_H
#define SENSOR_DRIVER_H

#include <Arduino.h>
#include "device_defines.h"

// ICM-42607-P 寄存器地址定义
#define ICM42607_REG_DEVICE_CONFIG     0x01
#define ICM42607_REG_PWR_MGMT0         0x1F
#define ICM42607_REG_GYRO_CONFIG0      0x20
#define ICM42607_REG_ACCEL_CONFIG0     0x21
#define ICM42607_REG_ACCEL_DATA_X1     0x0B
#define ICM42607_REG_GYRO_DATA_X1      0x11
#define ICM42607_REG_TEMP_DATA1        0x09
#define ICM42607_REG_FIFO_CONFIG1      0x28
#define ICM42607_REG_FIFO_COUNT        0x2D
#define ICM42607_REG_FIFO_DATA         0x30
#define ICM42607_REG_INT_STATUS        0x2F
#define ICM42607_REG_WHO_AM_I          0x75

// 设备 ID
#define ICM42607_WHO_AM_I_VALUE        0x60

/**
 * @brief 初始化传感器
 * @return true 成功, false 失败
 */
bool sensor_init(void);

/**
 * @brief 配置传感器参数
 * @param accel_fs 加速度计量程
 * @param gyro_fs 陀螺仪量程
 * @param accel_odr 加速度计 ODR
 * @param gyro_odr 陀螺仪 ODR
 */
void sensor_configure(uint8_t accel_fs, uint8_t gyro_fs, uint8_t accel_odr, uint8_t gyro_odr);

/**
 * @brief 读取加速度计数据
 * @param x X轴加速度输出 (g)
 * @param y Y轴加速度输出 (g)
 * @param z Z轴加速度输出 (g)
 */
void sensor_read_accel(float *x, float *y, float *z);

/**
 * @brief 读取陀螺仪数据
 * @param x X轴角速度输出 (dps)
 * @param y Y轴角速度输出 (dps)
 * @param z Z轴角速度输出 (dps)
 */
void sensor_read_gyro(float *x, float *y, float *z);

/**
 * @brief 读取温度数据
 * @return 温度值 (°C)
 */
float sensor_read_temp(void);

/**
 * @brief 检查数据是否就绪
 * @return true 数据就绪
 */
bool sensor_data_ready(void);

/**
 * @brief 进入低功耗模式
 */
void sensor_enter_low_power(void);

/**
 * @brief 唤醒传感器
 */
void sensor_wakeup(void);

/**
 * @brief 自检
 * @return true 自检通过
 */
bool sensor_self_test(void);

/**
 * @brief 获取加速度计灵敏度
 * @param fs 量程设置
 * @return 灵敏度 (LSB/g)
 */
float sensor_get_accel_sensitivity(uint8_t fs);

/**
 * @brief 获取陀螺仪灵敏度
 * @param fs 量程设置
 * @return 灵敏度 (LSB/dps)
 */
float sensor_get_gyro_sensitivity(uint8_t fs);

#endif // SENSOR_DRIVER_H
