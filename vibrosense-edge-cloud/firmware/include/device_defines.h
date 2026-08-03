/**
 * @file device_defines.h
 * @brief 设备定义、协议结构体、硬件引脚配置
 * @version 2.0
 * @date 2025-05-25
 *
 * 基于 ESP32-S3-FH4R2 + ICM-42607-P 的振动监测边缘计算节点
 */

#ifndef DEVICE_DEFINES_H
#define DEVICE_DEFINES_H

#pragma pack(push, 1)  // 强制 1 字节对齐，工业协议必备

#include <stdint.h>

// =====================================================
// 硬件引脚定义 (ESP32-S3 + ICM-42607-P SPI)
// =====================================================
#define PIN_SPI_CS      13      // SPI 片选
#define PIN_SPI_SCK     12      // SPI 时钟
#define PIN_SPI_MISO    10       // SPI MISO (数据输入)
#define PIN_SPI_MOSI    11       // SPI MOSI (数据输出)
#define PIN_INT1        9       // 传感器中断引脚
#define PIN_INT2        14       // 传感器中断引脚2 (可选)
#define PIN_LED         2       // 状态 LED

// =====================================================
// 传感器配置常量 (ICM-42607-P)
// =====================================================
// 加速度计量程
#define ACCEL_FS_2G     0x03    // ±2g
#define ACCEL_FS_4G     0x02    // ±4g
#define ACCEL_FS_8G     0x01    // ±8g
#define ACCEL_FS_16G    0x00    // ±16g

// 陀螺仪量程
#define GYRO_FS_250DPS  0x03    // ±250 dps
#define GYRO_FS_500DPS  0x02    // ±500 dps
#define GYRO_FS_1000DPS 0x01    // ±1000 dps
#define GYRO_FS_2000DPS 0x00    // ±2000 dps

// ODR (Output Data Rate) 配置值
// 加速度计 ODR
#define ACCEL_ODR_1_6KHZ    0x05    // 1.6 kHz (LN mode)
#define ACCEL_ODR_800HZ     0x06    // 800 Hz (LN mode)
#define ACCEL_ODR_400HZ     0x07    // 400 Hz (LP/LN mode)
#define ACCEL_ODR_200HZ     0x08    // 200 Hz (LP/LN mode)
#define ACCEL_ODR_100HZ     0x09    // 100 Hz (LP/LN mode)
#define ACCEL_ODR_50HZ      0x0A    // 50 Hz (LP/LN mode)
#define ACCEL_ODR_25HZ      0x0B    // 25 Hz (LP/LN mode)
#define ACCEL_ODR_12_5HZ    0x0C    // 12.5 Hz (LP/LN mode)

// 上电后等待滤波器、传感器温度和零偏进入稳定状态，再开始正式上报。
#define STARTUP_WARMUP_FRAMES 5

// 陀螺仪 ODR
#define GYRO_ODR_1_6KHZ     0x05    // 1.6 kHz
#define GYRO_ODR_800HZ      0x06    // 800 Hz
#define GYRO_ODR_400HZ      0x07    // 400 Hz
#define GYRO_ODR_200HZ      0x08    // 200 Hz
#define GYRO_ODR_100HZ      0x09    // 100 Hz
#define GYRO_ODR_50HZ       0x0A    // 50 Hz
#define GYRO_ODR_25HZ       0x0B    // 25 Hz
#define GYRO_ODR_12_5HZ     0x0C    // 12.5 Hz

// =====================================================
// 通信协议魔数定义
// =====================================================
#define MAGIC_UPLINK        0x5549A54D  // 上行数据包魔数
#define MAGIC_DOWNLINK      0x4DA54955  // 下行控制包魔数
#define TAIL_VALUE          0xA5A5      // 包尾魔数

// =====================================================
// 命令字定义
// =====================================================
#define CMD_FEATURE_REPORT  0x10    // 特征值上报
#define CMD_CONTROL          0x02    // 控制指令下发
#define CMD_ACK              0x11    // 应答包

// =====================================================
// 报警状态码
// =====================================================
#define ALARM_STATUS_NORMAL      0x00    // 正常
#define ALARM_STATUS_RMS_WARN    0x01    // RMS 超标
#define ALARM_STATUS_KURT_WARN   0x02    // 峭度超标
#define ALARM_STATUS_CRITICAL    0x03    // 双超标（紧急）

// =====================================================
// 设备配置结构体
// =====================================================
typedef struct {
    // WiFi 配置
    char ssid[32];
    char password[32];

    // 设备信息
    uint8_t device_address;         // 设备地址码

    // 传感器配置
    uint8_t accel_fs;               // 加速度计量程 (ACCEL_FS_xxx)
    uint8_t gyro_fs;                // 陀螺仪量程 (GYRO_FS_xxx)
    uint8_t accel_odr;              // 加速度计 ODR
    uint8_t gyro_odr;               // 陀螺仪 ODR
    uint8_t axis_mode;              // 轴模式: 1=单轴(Z), 3=三轴

    // 采样配置
    uint16_t sample_duration_sec;   // 每次采样持续时间（秒）
    uint16_t sample_interval_sec;   // 采样间隔（秒）

    // 报警阈值
    float velocity_threshold;       // 速度报警阈值 (mm/s)
    float kurtosis_threshold;       // 峭度报警阈值

    // 管理员密码
    uint32_t admin_password;        // 管理员密码（由私有构建配置）

    // 时间同步标志
    bool time_valid;                // 时间是否已同步
} DeviceConfig;

// =====================================================
// 传感器上报特征值数据包（ESP32 → Web）
// 固定长度 53 字节，命令字 0x10
// =====================================================
typedef struct {
    uint32_t header;        // 魔数 0x5549A54D
    uint8_t  cmd;           // 命令字 0x10
    uint8_t  device_addr;   // 设备地址
    uint8_t  alarm_status;  // 综合报警状态
    uint8_t  battery;       // 电池电量 0-100
    float    x_velocity;    // X轴速度有效值 (mm/s)
    float    y_velocity;    // Y轴速度有效值 (mm/s)
    float    z_velocity;    // Z轴速度有效值 (mm/s)
    float    x_kurtosis;    // X轴峭度指标
    float    y_kurtosis;    // Y轴峭度指标
    float    z_kurtosis;    // Z轴峭度指标
    float    x_accel_peak;  // X轴加速度峰值 (g)
    float    y_accel_peak;  // Y轴加速度峰值 (g)
    float    z_accel_peak;  // Z轴加速度峰值 (g)
    float    x_disp_p2p;    // X轴位移峰峰值 (μm)
    float    y_disp_p2p;    // Y轴位移峰峰值 (μm)
    float    z_disp_p2p;    // Z轴位移峰峰值 (μm)
} FeatureReportPacket;      // 共 53 字节

// =====================================================
// 网页下发控制指令包（Web → ESP32）
// 固定长度 17 字节，命令字 0x02
// =====================================================
typedef struct {
    uint32_t header;            // 魔数 0x4DA54955
    float    velocity_threshold;// 速度报警阈值 (mm/s)
    float    kurtosis_threshold;// 峭度报警阈值
    uint32_t admin_password;    // 管理员密码
} ControlCommandPacket;         // 共 17 字节

// =====================================================
// 传感器状态应答包（ESP32 → Web）
// 固定长度 7 字节，命令字 0x11
// =====================================================
typedef struct {
    uint32_t header;        // 魔数 0x5549A54D
    uint8_t  cmd;           // 命令字 0x11
    uint8_t  status;        // 执行状态: 0=成功, 1=失败
    uint8_t  reserved;      // 保留字节
} AckResponsePacket;        // 共 7 字节

// =====================================================
// CSV 数据行结构（用于历史记录）
// 格式: 时间戳,X_速度,X_峭度,X_加速度峰值,X_位移峰峰值,Y_速度,Y_峭度,Y_加速度峰值,Y_位移峰峰值,Z_速度,Z_峭度,Z_加速度峰值,Z_位移峰峰值,报警状态,温度
// =====================================================
typedef struct {
    char timestamp[20];     // "YYYY-MM-DD HH:MM:SS"
    float x_velocity;
    float x_kurtosis;
    float x_accel_peak;     // X轴加速度峰值 (g)
    float x_disp_p2p;       // X轴位移峰峰值 (μm)
    float y_velocity;
    float y_kurtosis;
    float y_accel_peak;
    float y_disp_p2p;
    float z_velocity;
    float z_kurtosis;
    float z_accel_peak;
    float z_disp_p2p;
    uint8_t alarm_status;
    float temperature;      // 采样帧温度 (°C)，0.0f 表示无效
} CSVDataRow;

// =====================================================
// 全局变量声明
// =====================================================
extern DeviceConfig g_config;
extern bool g_time_valid;

#pragma pack(pop)

#endif // DEVICE_DEFINES_H
