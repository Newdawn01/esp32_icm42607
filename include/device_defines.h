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
// packet_type 字段的取值：
//   0x01 = 原始波形长包（专家模式，狂发波形）
//   0x02 = 边缘计算特征短包（巡检模式，只发特征）
//   最高位 0x80 = 离线续传标志，可与其他类型按位或组合
#define PACKET_TYPE_RAW         0x01
#define PACKET_TYPE_FEATURE     0x02
#define PACKET_RETRANSMIT_FLAG  0x80

// ----------------------------------------------------
// 全局运行模式开关
// ----------------------------------------------------
// expert_mode = true  → 专家模式：狂发原始波形 (PACKET_TYPE_RAW)
// expert_mode = false → 巡检模式：本地算特征，只发短包 (PACKET_TYPE_FEATURE)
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
    // 注意：申请能容纳最大三轴数据的内存 (128*3 = 384 个 int16_t，即 768 字节)
    int16_t  data[384];   // 数据缓冲区
    // 不在此处定义 tail，帧尾在发送前动态拼接到 data 末尾
};

// ----------------------------------------------------
// 边缘计算特征短包载荷（4 字节对齐，共 16 字节）
// ----------------------------------------------------
// 为什么要注意对齐？
// 因为 ARM 架构（ESP32-S3 的 CPU）读 float 时，
// 如果地址不是 4 的倍数，就会"卡一下"（非对齐访问异常），
// 轻则变慢，重则直接崩溃。所以我们手动塞 3 个保留字节，
// 让整个结构体恰好 16 字节，干干净净。
struct FeaturePayload {
    float    rms;              // 均方根值 (g)
    float    peak;             // 峰值 (g)
    float    kurtosis;         // 皮尔逊峭度（正常=3.0）
    uint8_t  battery_level;    // 电量 0-100
    uint8_t  _reserved[3];    // 填充字节，保证 4 字节对齐
};

// ----------------------------------------------------
// 新版协议：特征短包 (Cmd: 0x10, packet_type = 0x02)
// ----------------------------------------------------
// 和 IndustrialDataPacket 共用同一个 16 字节包头，
// 接收端靠 packet_type 字段区分是"长包"还是"短包"。
struct FeatureDataPacket {
    uint32_t header;        // 0x5549A54D
    uint16_t length;        // sizeof(FeaturePayload) = 16
    uint8_t  cmd;           // 0x10
    uint8_t  address;       // 节点地址
    uint16_t seq_num;       // 包序号
    uint8_t  packet_type;   // PACKET_TYPE_FEATURE (0x02)
    uint16_t sample_rate;   // 当前采样率
    uint8_t  axis_mode;     // 1=单轴, 3=三轴
    uint8_t  battery;       // 电量 0-100
    uint8_t  reserved;      // 补位字节
    FeaturePayload payload; // 特征载荷（16 字节）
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
    uint8_t  ack_cmd;     // 0x01(模式) 或 0x02(参数)
    uint8_t  status;      // 0x00 成功
    uint16_t tail;        // 0xA5A5
};

#pragma pack(pop) // 恢复默认对齐
#endif
