# ESP32-S3 振动监测边缘计算节点

基于 ESP32-S3 + ICM-42607-P 的工业级振动监测系统，实现"传感器→边缘计算→Web可视化"全链路闭环，无需上位机。

## 核心特性

- **15参数边缘计算** — 速度RMS、峭度、加速度峰值、位移峰峰值（三轴×4 + 温度×3），全部在设备端实时完成
- **工业级信号处理** — 二阶Butterworth HPF、温度漂移补偿（四层防御）、3σ离群值剔除、EMA输出平滑、报警延迟确认
- **自适应阈值** — EMA基线追踪 + 温度感知，设备自动适应不同工况，无需人工调参
- **即插即用Web界面** — 内置完整SPA，浏览器访问即看实时数据、趋势图、时域波形、FFT频谱
- **多设备管理** — 局域网自动发现（mDNS + IP扫描），统一仪表盘，批量OTA升级
- **本地网关工具** — vibe-gateway：自动扫描传感器，localhost:8080统一访问，可打包exe零依赖运行

## 硬件

| 组件 | 型号 |
|------|------|
| MCU | ESP32-S3-FH4R2 (4MB Flash, 2MB PSRAM) |
| 传感器 | ICM-42607-P 6轴IMU (SPI, 800Hz) |
| 供电 | USB 5V / 3.3V |

## 快速开始

```bash
# 编译烧录
pio run -t upload        # 固件
pio run -t uploadfs      # 网页

# 配网
# 开机 → 连接 sensor-XXXX AP → 浏览器访问 192.168.4.1 → 输入WiFi密码

# 访问
# 浏览器打开 http://<设备IP> 或 http://sensor-XXXX.local
```

## 技术栈

- **固件**: Arduino + ESP-IDF + FreeRTOS（双任务架构）
- **Web**: ESPAsyncWebServer + WebSocket 二进制推送（53字节特征包）
- **前端**: 单文件SPA（~106KB），零外部依赖，自研Canvas图表
- **网关**: Python + aiohttp + websockets + pystray（可打包exe）
- **构建**: PlatformIO

## 架构

```
ICM-42607-P ──SPI──▶ ESP32-S3
                      │
         ┌────────────┼────────────┐
         │ sampler_task │  web_task   │
         │ (Core 1)    │  (Core 0)   │
         │ FIFO读取    │  DSP处理    │
         │ Queue发送   │  Web服务    │
         │             │  WebSocket  │
         │             │  存储/滤波  │
         └─────────────┴─────────────┘
                      │
              ┌───────┴───────┐
              │   浏览器前端    │
              │ 实时数据/图表   │
              │ 波形/FFT频谱   │
              │ OTA升级/配置   │
              └───────────────┘
```

## 项目结构

```
├── src/                    # 固件源码
│   ├── main.ino            # 主程序（FreeRTOS双任务）
│   ├── sensor_driver.cpp   # ICM-42607-P驱动
│   ├── dsp_engine.cpp      # 数字信号处理
│   ├── temp_calib_manager.cpp  # 温度漂移补偿
│   ├── output_filter.cpp   # 输出滤波层
│   ├── baseline_manager.cpp    # 自适应阈值
│   ├── web_server.cpp      # Web服务+API
│   ├── storage_manager.cpp # CSV存储
│   └── config_manager.cpp  # NVS配置
├── include/                # 头文件
├── data/                   # 前端文件
│   ├── index.html          # 主界面SPA（~106KB）
│   └── backup.html         # 崩溃恢复页
├── docs/                   # 文档（10份）
└── vibe-gateway/           # 本地网关工具
    ├── gateway.py          # 网关主程序
    └── index.html          # 仪表盘页面
```

## 功能清单

### 固件
- 周期采样（每分钟唤醒，传感器休眠省电）
- 15参数边缘计算（DSP v5.0）
- 四层温度漂移补偿（上电校准 + 在线学习 + 温补 + 基线感知）
- WebSocket二进制推送 + HTTP REST API（16个端点）
- OTA双通道升级（固件 + 网页）+ 双分区回滚
- Captive Portal配网（Apple/Android/Windows）
- 硬件看门狗 + BOOT恢复出厂 + backup.html崩溃恢复

### 前端
- 多设备仪表盘（卡片网格 + mDNS发现 + 分组管理）
- 设备详情页（4参数×3轴表格 + 趋势图 + 波形图）
- FFT频谱分析（纯前端radix-2 FFT + 汉宁/汉明窗 + dB刻度）
- 时域波形采集（X/Y/Z轴 + 200ms/500ms/1s）
- 参数下发控制面板
- 批量OTA升级
- 温度与校准面板

### 网关
- 自动扫描局域网传感器
- 系统托盘常驻 + localhost:8080统一访问
- API透明代理
- 可打包exe零依赖运行

## 许可证

MIT License
