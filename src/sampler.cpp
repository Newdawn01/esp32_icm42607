#include "sampler.h"
#include <Arduino.h>
#include <SPI.h>
#include "device_defines.h"
#include "config_manager.h"
static const char *TAG = "SAMPLER";

// SPI 设置
SPIClass *vibSPI = NULL;
const int spiClk = 10000000; // 10 MHz

void initSensor(void){
    delay(10);
    SPI.begin(SCK_PIN ,MISO_PIN ,MOSI_PIN ,CS_VIB_PIN );
    pinMode(CS_VIB_PIN,OUTPUT);
    digitalWrite(CS_VIB_PIN,HIGH);
}
    
// 配置传感器寄存器
void writeRegister(uint8_t reg,uint8_t value){//辅助函数写寄存器
    digitalWrite(CS_VIB_PIN,LOW);
    SPI.transfer(reg & 0x7F); // 最高位为 0 表示写入
    SPI.transfer(value);
    digitalWrite(CS_VIB_PIN, HIGH);
}

uint8_t readRegister(uint8_t reg){//辅助函数读寄存器
    digitalWrite(CS_VIB_PIN,LOW);
    SPI.transfer(reg | 0x80); // 最高位为 1 表示读取
    uint8_t value = SPI.transfer(0x00);
    digitalWrite(CS_VIB_PIN, HIGH);
    return value;
}

void initsensor_iis3dwb(uint8_t axis_mode) {//FIFO读取新版本
    SPI.beginTransaction(SPISettings(10000000, MSBFIRST, SPI_MODE0));

    // 第1步：软复位传感器，清除所有状态
    writeRegister(0x12, 0x44); // CTRL3_C (0x12): SW_RESET=1, IF_INC=1
    delay(10);  // 等待复位完成

    // 第2步：确保传感器处于关机状态
    writeRegister(0x10, 0x00); // CTRL1_XL: 关机
    delay(5);

    // 第3步：清空FIFO - 先配置为Bypass模式丢弃旧数据
    writeRegister(0x0A, 0x00); // FIFO_CTRL4: Bypass模式（丢弃所有数据）
    delay(2);

    // 重新设置 FIFO 阈值寄存器
    uint16_t watermark = (axis_mode == 3) ? 128 : 256;
    writeRegister(0x07, watermark & 0xFF);
    writeRegister(0x08, (watermark >> 8) & 0x01);

    // 配置 FIFO 采样率与模式 ---
    writeRegister(0x09, 0x0A); // FIFO_CTRL3: BDR_XL = 26.667kHz
    writeRegister(0x0A, 0x06); // FIFO_CTRL4: Continuous 连续模式

    // 配置硬件门铃 (INT1) ---
    writeRegister(0x0D, 0x08); // INT1_CTRL: 只启用FIFO阈值中断

    // 启动传感器 ---
    writeRegister(0x10, 0xA4); // CTRL1_XL: ODR=26.667kHz, FS=16g
    set_sensor_range(currentConfig.range);
    SPI.endTransaction();
}

void read_sensor_fifo_burst(int16_t *out_buffer, uint16_t sample_count, uint8_t axis_mode){//FIFO读取新版本
    SPI.beginTransaction(SPISettings(10000000,MSBFIRST,SPI_MODE0));
    digitalWrite(CS_VIB_PIN,LOW);
    SPI.transfer(0xF8); // 0x78 | 0x80 = 0xF8 (最高位置 1 表示读取)
    for (uint16_t i = 0; i < sample_count; i++) {
        // 每个 FIFO 字有 7 个字节 (1个TAG + 6个加速度数据)
        uint8_t tag = SPI.transfer(0x00); // 第1字节：TAG标签 (标识这包是啥)
        uint8_t xl  = SPI.transfer(0x00); // 第2字节：X低位
        uint8_t xh  = SPI.transfer(0x00); // 第3字节：X高位
        uint8_t yl  = SPI.transfer(0x00); // 第4字节：Y低位
        uint8_t yh  = SPI.transfer(0x00); // 第5字节：Y高位
        uint8_t zl  = SPI.transfer(0x00); // 第6字节：Z低位
        uint8_t zh  = SPI.transfer(0x00); // 第7字节：Z高位
        if (axis_mode == 3) {// 三轴模式
            out_buffer[i*3 + 0] = (int16_t)(xh << 8 | xl);
            out_buffer[i*3 + 1] = (int16_t)(yh << 8 | yl);
            out_buffer[i*3 + 2] = (int16_t)(zh << 8 | zl);
        } 
        else if (axis_mode == 1) {// 单轴模式
            out_buffer[i] = (int16_t)(zh << 8 | zl);
        }
    }
    digitalWrite(CS_VIB_PIN,HIGH);
    SPI.endTransaction();
}
void set_sensor_range(uint8_t range_index) {
    uint8_t fs_bits = 0x04; // 默认给 ±16g (最安全)
    
    // 按照数据手册翻译成对应的寄存器位
    switch(range_index) {
        case 0: fs_bits = 0x00; break; // 00 -> ±2g
        case 1: fs_bits = 0x08; break; // 10 -> ±4g
        case 2: fs_bits = 0x0C; break; // 11 -> ±8g
        case 3: fs_bits = 0x04; break; // 01 -> ±16g
    }

    // 1. 读出当前的 CTRL1_XL (0x10) 寄存器状态
    uint8_t ctrl1_val = readRegister(0x10); 
    
    // 2. 蒙版清零：把第 3 位和第 2 位强制变成 0，其他位保持不变
    // 0x0C 的二进制是 00001100，取反(~0x0C)就是 11110011
    ctrl1_val &= ~(0x0C); 
    
    // 3. 填入新的挡位
    ctrl1_val |= fs_bits; 
    
    // 4. 写回芯片
    writeRegister(0x10, ctrl1_val);
    
    Serial.printf("[SENSOR] 硬件量程已物理切换! 当前挡位索引: %d\n", range_index);
}