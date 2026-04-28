#ifndef SAMPLER_H
#define SAMPLER_H

#include <stdint.h>
#include "device_defines.h"

void initSensor(void);
void initsensor_iis3dwb(uint8_t axis_mode);
uint16_t read_sensor_fifo_burst(int16_t *out_buffer, uint16_t sample_count, uint8_t axis_mode);
uint16_t get_fifo_fill_level(void);
uint8_t readRegister(uint8_t reg);
void set_sensor_range(uint8_t range_index);
int16_t readRawData(void);

// 调试计数器（sampler.cpp 中定义）
extern uint32_t dbg_fifo_zero;
extern uint32_t dbg_fifo_has_data;
extern uint32_t dbg_tag_pass;
extern uint32_t dbg_tag_fail;
extern uint16_t dbg_last_fifo_fill;
extern uint8_t  dbg_last_tag;

#endif
