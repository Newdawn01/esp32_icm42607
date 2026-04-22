#ifndef SAMPLER_H
#define SAMPLER_H

#include <stdint.h>
#include "device_defines.h"

//初始化IIS3DWB传感器SPI引脚
void initSensor(void);

// 【修复错误】：新增对齐配置寄存器的函数声明
void initsensor_iis3dwb(uint8_t axis_mode);

// FIFO 突发读取新版本
void read_sensor_fifo_burst(int16_t *out_buffer, uint16_t sample_count, uint8_t axis_mode);

// 寄存器读写辅助函数
uint8_t readRegister(uint8_t reg);
void set_sensor_range(uint8_t range_index);
// (如果之前有旧的声明可以保留，不影响)
int16_t readRawData(void);

#endif