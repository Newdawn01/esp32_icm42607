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

// ----------------------------------------------------
// 双模包头类型定义
// ----------------------------------------------------
#define PACKET_TYPE_RAW         0x01
#define PACKET_TYPE_FEATURE     0x02
#define PACKET_RETRANSMIT_FLAG  0x80

// ----------------------------------------------------
// 报警状态码（FeaturePayload.alarm_status 字段）
// ----------------------------------------------------
#define ALARM_STATUS_NORMAL     0x00
#define ALARM_STATUS_RMS_WARN   0x01
#define ALARM_STATUS_KURT_WARN  0x02
#define ALARM_STATUS_CRITICAL   0x03

// ----------------------------------------------------
// 全局运行模式开关
// ----------------------------------------------------
extern bool expert_mode;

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
    // 边缘智能报警阈值（上位机可远程修改，存入 Flash 持久化）
    float rms_threshold;    // RMS 报警阈值 (g)，默认 5.0
    float kurtosis_threshold; // 峭度报警阈值，默认 6.0
} DeviceConfig;

// ----------------------------------------------------
// 新版协议：数据上报包 (Cmd: 0x10) —— 原始波形长包
// ----------------------------------------------------
struct IndustrialDataPacket{
    uint32_t header;      // 0x5549A54D (Uplink)
    uint16_t length;      // 动态长度：单轴512，三轴768
    uint8_t  cmd;         // 0x10
    uint8_t  address;     // 节点地址
    uint16_t seq_num;     // 包序号
    uint8_t  packet_type; // 包类型：PACKET_TYPE_RAW 或 PACKET_TYPE_RAW|PACKET_RETRANSMIT_FLAG
    uint16_t sample_rate; // 当前采样率
    uint8_t  axis_mode;   // 1=单轴(Z), 3=三轴(XYZ)
    uint8_t  battery;     // 电量 0-100
    uint8_t  reserved;    // 补位字节
    int16_t  data[384];   // 数据缓冲区
};

// ----------------------------------------------------
// 边缘计算特征短包载荷（4 字节对齐，共 24 字节）
// ----------------------------------------------------
// 新增 pk_pk（峰峰值）和 alarm_status（报警状态）
// alarm_status 让上位机一眼看出这台机器是否正常：
//   0x00 = 绿灯（正常）
//   0x01 = 黄灯（RMS 超标）
//   0x02 = 橙灯（峭度超标）
//   0x03 = 红灯（RMS+峭度双超标，紧急！）
struct FeaturePayload {
    float    rms;              // 均方根值 (g)
    float    peak;             // 峰值 (g)
    float    pk_pk;            // 峰峰值 (g) —— 波峰到波谷的全幅摆动
    float    kurtosis;         // 皮尔逊峭度（正常=3.0）
    uint8_t  battery_level;    // 电量 0-100
    uint8_t  alarm_status;     // 报警状态：ALARM_STATUS_xxx
    uint8_t  _reserved[6];    // 填充到24字节：4+4+4+4+1+1+6=24，保证4字节对齐
};

// ----------------------------------------------------
// 新版协议：特征短包 (Cmd: 0x10, packet_type = 0x02)
// ----------------------------------------------------
struct FeatureDataPacket {
    uint32_t header;        // 0x5549A54D
    uint16_t length;        // sizeof(FeaturePayload) = 24
    uint8_t  cmd;           // 0x10
    uint8_t  address;       // 节点地址
    uint16_t seq_num;       // 包序号
    uint8_t  packet_type;   // PACKET_TYPE_FEATURE (0x02)
    uint16_t sample_rate;   // 当前采样率
    uint8_t  axis_mode;     // 1=单轴, 3=三轴
    uint8_t  battery;       // 电量 0-100
    uint8_t  reserved;      // 补位字节
    FeaturePayload payload; // 特征载荷（24 字节）
    uint16_t tail;          // 0xA5A5
};

// ----------------------------------------------------
// 新版协议：控制指令应答包 ACK (Cmd: 0x11)
// ----------------------------------------------------
struct AckPacket {
    uint32_t header;      // 0x5549A54D
    uint16_t length;      // 0x0003
    uint8_t  cmd;         // 0x11
    uint8_t  address;     // 节点地址
    uint8_t  ack_cmd;     // 0x01~0x05
    uint8_t  status;      // 0x00 成功
    uint16_t tail;        // 0xA5A5
};

#pragma pack(pop) // 恢复默认对齐
#endif
