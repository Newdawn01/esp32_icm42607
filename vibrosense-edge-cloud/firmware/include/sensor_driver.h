/**
 * @file sensor_driver.h
 * @brief ICM-42607-P 传感器驱动头文件 (v3.1 — 数据手册确认地址)
 * 数据来源: ICM-42607-P Datasheet DS-000417 Rev 1.2
 */

#ifndef SENSOR_DRIVER_H
#define SENSOR_DRIVER_H

#include <Arduino.h>
#include <SPI.h>
#include "device_defines.h"

// =====================================================
// User Bank 0 寄存器 (直接访问)
// =====================================================
#define ICM42607_REG_DEVICE_CONFIG     0x00
#define ICM42607_REG_INT_CONFIG        0x06
#define ICM42607_REG_FIFO_CONFIG       0x04   // FIFO 模式 (bit7:6)
#define ICM42607_REG_TEMP_DATA1        0x09
#define ICM42607_REG_ACCEL_DATA_X1     0x0B
#define ICM42607_REG_GYRO_DATA_X1      0x11
#define ICM42607_REG_PWR_MGMT0         0x1F
#define ICM42607_REG_GYRO_CONFIG0      0x20
#define ICM42607_REG_ACCEL_CONFIG0     0x21
#define ICM42607_REG_FIFO_CONFIG1      0x28   // FIFO bypass/mode
#define ICM42607_REG_FIFO_CONFIG2      0x29   // FIFO watermark [7:0]
#define ICM42607_REG_FIFO_CONFIG3      0x2A   // FIFO watermark [11:8]
#define ICM42607_REG_INT_SOURCE0       0x2B   // INT1 中断源路由
#define ICM42607_REG_INT_SOURCE1       0x2C
#define ICM42607_REG_INT_STATUS_DRDY   0x39   // 数据就绪中断状态
#define ICM42607_REG_INT_STATUS        0x3A   // 综合中断状态
#define ICM42607_REG_INT_STATUS2       0x3B
#define ICM42607_REG_INT_STATUS3       0x3C
#define ICM42607_REG_FIFO_COUNTH       0x3D   // 注意: 必须先读 COUNTL!
#define ICM42607_REG_FIFO_COUNTL       0x3E   // 读此寄存器锁定 COUNTH
#define ICM42607_REG_FIFO_DATA         0x3F
#define ICM42607_REG_WHO_AM_I          0x75
#define ICM42607_WHO_AM_I_VALUE        0x60

// MREG 间接访问寄存器
#define ICM42607_REG_BLK_SEL_W         0x79
#define ICM42607_REG_MADDR_W           0x7A
#define ICM42607_REG_M_W               0x7B
#define ICM42607_REG_BLK_SEL_R         0x7C
#define ICM42607_REG_MADDR_R           0x7D
#define ICM42607_REG_M_R               0x7E

// =====================================================
// MREG1 寄存器地址 (需间接访问, BLK_SEL=0x00)
// =====================================================
#define MREG1_FIFO_CONFIG5             0x01   // FIFO 数据源使能
#define MREG1_SENSOR_CONFIG3           0x06   // APEX_DISABLE

// FIFO_CONFIG5 (MREG1, 0x01) 位定义
#define FIFO_CONFIG5_WM_GT_TH         (1 << 5)
#define FIFO_CONFIG5_HIRES_EN         (1 << 3)
#define FIFO_CONFIG5_TMST_EN          (1 << 2)
#define FIFO_CONFIG5_GYRO_EN          (1 << 1)
#define FIFO_CONFIG5_ACCEL_EN         (1 << 0)

// SENSOR_CONFIG3 (MREG1, 0x06) 位定义
#define SENSOR_CONFIG3_APEX_DISABLE   (1 << 6)

// =====================================================
// FIFO_CONFIG (0x04) 位定义 — FIFO 模式
// bit[7:6]: 00=stream(覆盖), 01=stop-on-full
// =====================================================
#define FIFO_CONFIG_MODE_STREAM        (0 << 6)
#define FIFO_CONFIG_MODE_STOP          (1 << 6)

// =====================================================
// FIFO_CONFIG1 (0x28) 位定义 — bypass + mode
// bit1: 0=stream, 1=stop-full
// bit0: 0=normal, 1=bypass
// =====================================================
#define FIFO_CONFIG1_STREAM            (0 << 1)
#define FIFO_CONFIG1_STOP              (1 << 1)
#define FIFO_CONFIG1_BYPASS            (1 << 0)
#define FIFO_CONFIG1_NORMAL            (0 << 0)

// =====================================================
// INT_SOURCE0 (0x2B) 位定义 — 路由到 INT1
// =====================================================
#define INT_SOURCE0_FIFO_THS_INT1_EN   (1 << 2)
#define INT_SOURCE0_FIFO_FULL_INT1_EN  (1 << 1)

// =====================================================
// INT_STATUS (0x3A) 位定义
// =====================================================
#define INT_STATUS_FIFO_THS            (1 << 2)
#define INT_STATUS_FIFO_FULL           (1 << 1)

// =====================================================
// INT_CONFIG (0x02) 位定义
// =====================================================
#define INT_CONFIG_INT1_POLARITY_HIGH  (1 << 0)
#define INT_CONFIG_INT1_PUSH_PULL     (1 << 1)

// =====================================================
// FIFO 参数
// 仅加速度计模式: Packet 1 = 8 字节 (1 header + 6 XYZ + 1 temp)
// =====================================================
#define FIFO_BYTES_PER_SAMPLE          8
#define FIFO_WATERMARK_SAMPLES         128
#define FIFO_WATERMARK_BYTES           (FIFO_WATERMARK_SAMPLES * FIFO_BYTES_PER_SAMPLE)

#define SPI_MUTEX_TIMEOUT_MS           100

// =====================================================
// 函数声明
// =====================================================
void spi_mutex_init(void);

bool sensor_init(void);
void sensor_configure(uint8_t accel_fs, uint8_t gyro_fs, uint8_t accel_odr, uint8_t gyro_odr);

bool sensor_init_fifo(uint16_t watermark);
uint16_t sensor_fifo_level(void);
uint16_t sensor_fifo_burst_read(int16_t *out, uint16_t max_samples);

void sensor_write_reg(uint8_t reg, uint8_t value);
uint8_t sensor_read_reg(uint8_t reg);
void sensor_mreg_write(uint8_t blk_sel, uint8_t maddr, uint8_t value);
uint8_t sensor_mreg_read(uint8_t blk_sel, uint8_t maddr);

void sensor_read_accel(float *x, float *y, float *z);
void sensor_read_gyro(float *x, float *y, float *z);
float sensor_read_temp(void);
bool sensor_data_ready(void);

void sensor_enter_low_power(void);
void sensor_wakeup(void);
bool sensor_self_test(void);

float sensor_get_accel_sensitivity(uint8_t fs);
float sensor_get_gyro_sensitivity(uint8_t fs);

#endif // SENSOR_DRIVER_H
