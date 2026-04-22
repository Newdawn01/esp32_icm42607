#ifndef DEVICE_DEFINES_H
#define DEVICE_DEFINES_H
#pragma pack(push,1) // 强制 1 字节对齐，工业协议必备
#include <stdint.h> 

#define FFT_SIZE 512        

// 硬件引脚定义 (针对 ESP32-S3)
#define CS_VIB_PIN 11
#define SCK_PIN 10
#define MISO_PIN 8
#define MOSI_PIN 9
#define INT1_PIN 7

typedef struct {
    char ssid[32];          
    char password[32];      
    char targetIP[16];      
    uint8_t addressCode;    
    uint8_t range;          
    uint16_t sample_rate;
    uint8_t axis_mode;
    uint16_t heartbeat_s;
    uint16_t work_mode;     // 0:实时模式, 1:定时模式
    uint16_t interval_m;    // 采样间隔(分钟)
    uint16_t time_len_s;    // 采样长度(秒)
} DeviceConfig;

// ----------------------------------------------------
// 新版协议：数据上报包 (Cmd: 0x10)
// ----------------------------------------------------
struct IndustrialDataPacket{
    uint32_t header;      // 0x5549A54D (Uplink)
    uint16_t length;      // 动态长度：单轴512，三轴768
    uint8_t  cmd;         // 0x10
    uint8_t  address;     // 节点地址
    uint16_t seq_num;     // 包序号
    uint8_t  pkg_type;    // 0x00 实时, 0xFF 离线续传
    uint16_t sample_rate; // 当前采样率
    uint8_t  axis_mode;   // 1=单轴(Z), 3=三轴(XYZ)
    uint8_t  battery;     // 电量 0-100
    uint8_t  reserved;    // 补位字节
    // 注意：申请能容纳最大三轴数据的内存 (128*3 = 384 个 int16_t，即 768 字节)
    int16_t  data[384];   // 数据缓冲区
    // 不在此处定义 tail，帧尾在发送前动态拼接到 data 末尾
};

// ----------------------------------------------------
// 新版协议：控制指令应答包 ACK (Cmd: 0x11)
// ----------------------------------------------------
struct AckPacket {
    uint32_t header;      // 0x5549A54D
    uint16_t length;      // 0x0003
    uint8_t  cmd;         // 0x11
    uint8_t  address;     // 节点地址
    uint8_t  ack_cmd;     // 0x01(模式) 或 0x02(参数)
    uint8_t  status;      // 0x00 成功
    uint16_t tail;        // 0xA5A5
};

#pragma pack(pop) // 恢复默认对齐
#endif