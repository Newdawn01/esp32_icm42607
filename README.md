# ESP32-S3 振动监测边缘计算节点

基于 ESP32-S3-FH4R2 和 ICM-42607-P 传感器的振动监测边缘计算系统。

## 硬件配置

- **MCU**: ESP32-S3-FH4R2 (4MB Flash, 2MB PSRAM)
- **传感器**: ICM-42607-P 6轴 IMU (SPI 接口)
- **采样率**: 最高 1.6kHz
- **量程**: 加速度计 ±2g~±16g, 陀螺仪 ±250~±2000dps

## 功能特性

### 边缘计算
- 三轴速度有效值 (RMS) 计算
- 三轴峭度 (Kurtosis) 计算
- 高通滤波 + 时域积分
- 实时报警判断

### 网络服务
- ESPAsyncWebServer 异步 Web 服务器
- WebSocket 实时数据推送
- mDNS 设备发现 (`vibe-sensor.local`)
- AP 配网模式 (`VIBE_SENSOR_AP`)

### 数据存储
- LittleFS 文件系统
- CSV 历史数据存储（按日期）
- 7天滚动清理
- 异常时间戳标记 (1970-01-01)

### 时间同步
- NTP 网络校时（优先）
- WebSocket 反向注入（备用）

## 项目结构

```
├── data/
│   └── www/
│       └── index.html      # 前端网页
├── include/
│   ├── device_defines.h    # 设备定义、协议结构体
│   ├── config_manager.h    # 配置管理
│   ├── sensor_driver.h     # ICM-42607-P 驱动
│   ├── dsp_engine.h        # 数字信号处理
│   ├── storage_manager.h   # 存储管理
│   ├── web_server.h        # Web 服务器
│   └── time_sync.h         # 时间同步
├── src/
│   ├── main.ino            # 主程序
│   ├── config_manager.cpp
│   ├── sensor_driver.cpp
│   ├── dsp_engine.cpp
│   ├── storage_manager.cpp
│   ├── web_server.cpp
│   └── time_sync.cpp
├── partitions.csv          # 分区表 (4MB Flash)
└── platformio.ini          # PlatformIO 配置
```

## 通信协议

### 特征值上报包 (ESP32 → Web)
- 长度: 29 字节
- 命令字: 0x10
- 魔数: 0x5549A54D

| 偏移 | 字段 | 类型 | 说明 |
|------|------|------|------|
| 0 | header | uint32 | 魔数 0x5549A54D |
| 4 | cmd | uint8 | 命令字 0x10 |
| 5 | device_addr | uint8 | 设备地址 |
| 6 | alarm_status | uint8 | 报警状态 |
| 7 | battery | uint8 | 电量 |
| 8 | x_velocity | float | X轴速度 (mm/s) |
| 12 | y_velocity | float | Y轴速度 (mm/s) |
| 16 | z_velocity | float | Z轴速度 (mm/s) |
| 20 | x_kurtosis | float | X轴峭度 |
| 24 | y_kurtosis | float | Y轴峭度 |
| 28 | z_kurtosis | float | Z轴峭度 |

### 控制指令包 (Web → ESP32)
- 长度: 17 字节
- 命令字: 0x02
- 魔数: 0x4DA54955

| 偏移 | 字段 | 类型 | 说明 |
|------|------|------|------|
| 0 | header | uint32 | 魔数 0x4DA54955 |
| 4 | velocity_threshold | float | 速度阈值 |
| 8 | kurtosis_threshold | float | 峭度阈值 |
| 12 | admin_password | uint32 | 管理员密码 |

## API 接口

| 接口 | 方法 | 说明 |
|------|------|------|
| `/api/realtime` | GET | 获取当前特征值 |
| `/api/history` | GET | 获取历史 CSV 数据 |
| `/api/config` | POST | 修改配置参数 |
| `/api/status` | GET | 获取设备状态 |
| `/api/scan` | GET | 扫描 WiFi 网络 |
| `/api/wifi` | POST | 配置 WiFi |
| `/ws` | WebSocket | 实时数据推送 |

## 使用方法

### 1. 编译上传

```bash
# 安装 PlatformIO
pip install platformio

# 编译
pio run

# 上传
pio run --target upload

# 上传文件系统
pio run --target uploadfs
```

### 2. 配网

1. 首次启动自动进入 AP 模式
2. 连接热点 `VIBE_SENSOR_AP`
3. 访问 `http://192.168.4.1/config`
4. 输入 WiFi 账号密码
5. 设备自动重启并连接

### 3. 访问网页

- 通过 mDNS: `http://vibe-sensor.local`
- 通过 IP: `http://<设备IP>`

### 4. 扫描设备

在网页端点击"扫描新设备"，自动发现局域网内所有传感器。

## 传感器 ODR 配置

### 加速度计
| 值 | 频率 | 模式 |
|----|------|------|
| 0x05 | 1.6 kHz | LN |
| 0x06 | 800 Hz | LN |
| 0x07 | 400 Hz | LP/LN |
| 0x08 | 200 Hz | LP/LN |
| 0x09 | 100 Hz | LP/LN |
| 0x0A | 50 Hz | LP/LN |
| 0x0B | 25 Hz | LP/LN |
| 0x0C | 12.5 Hz | LP/LN |

### 陀螺仪
| 值 | 频率 |
|----|------|
| 0x05 | 1.6 kHz |
| 0x06 | 800 Hz |
| 0x07 | 400 Hz |
| 0x08 | 200 Hz |
| 0x09 | 100 Hz |
| 0x0A | 50 Hz |
| 0x0B | 25 Hz |
| 0x0C | 12.5 Hz |

## 默认配置

- 设备地址: 0
- 加速度计量程: ±16g
- 陀螺仪量程: ±2000dps
- 加速度计 ODR: 800Hz
- 陀螺仪 ODR: 800Hz
- 采样时长: 3秒
- 采样间隔: 1分钟
- 速度阈值: 5.0 mm/s
- 峭度阈值: 6.0
- 管理员密码: 123456

## 技术方案参考

本项目基于以下技术方案实现：
- 《ESP32-S3 固件开发方案说明书》
- 《方案1 技术路线：边缘存储与本地微型服务器（局域网方案）》

## License

MIT
