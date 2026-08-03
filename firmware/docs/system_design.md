# 温度漂移补偿 + 测量稳定性 — 系统架构设计

> 项目：ESP32-S3 + ICM-42607-P 振动监测边缘节点
> 版本：v1.0
> 日期：2025-06-04
> 架构师：高见远 (Bob)

---

## 1. 实现方案与框架选型

### 1.1 核心技术挑战

| 挑战 | 分析 | 策略 |
|------|------|------|
| 上电校准被振动污染 | 开机时设备可能正在振动，零偏校准会吸收振动信号导致基线偏移 | 上电校准增加振动检测保护：校准前采集数据检验标准差，超标则延迟重试 |
| 温度修正系数个体差异 | 每个 ICM-42607 芯片温漂系数不同，统一值精度不够 | 支持在线学习：在稳定运行期自动积累 (T, bias) 数据对，拟合个体化 k1/k2 |
| 基线温度感知复杂度 | 基线在不同温度下会偏移，但不应把温度漂移"学习"为正常 | 基线追踪前先做温补，使基线学习看到的是温补后的残余信号 |
| 协议兼容性 | FeatureReportPacket 固定 53 字节，WebSocket 协议已有客户端 | 协议版本字段复用 reserved 字节，新字段通过独立 JSON API 传输 |
| 内存预算 | ESP32-S3 SRAM 有限，新增模块需控制内存 | 新增 RAM < 2KB, Flash < 8KB；温补系数用 3×float=12B，输出滤波用滑动窗口≈360B |

### 1.2 框架选型

**不引入新框架**。纯 C/C++ 在 Arduino + ESP-IDF 已有 API 上实现：

- NVS 持久化：复用 `Preferences` 库（Arduino 内置）
- JSON 序列化：复用 `ArduinoJson@^7.0.4`（已在 platformio.ini）
- Web API：复用 `ESPAsyncWebServer`（已在 platformio.ini）
- 温度读取：复用 `sensor_read_temp()`（sensor_driver.cpp:423，已实现未调用）

### 1.3 架构模式

沿用现有双任务架构，新增 `temp_calib_manager` 模块以松耦合方式插入采样处理管线：

```
sampler_task (Core 1)  →  FIFO 数据  →  web_task (Core 0)
                                                    │
                                            ┌───────┴───────┐
                                            │  新处理管线：  │
                                            │  1. 温度采集   │
                                            │  2. 温漂补偿   │
                                            │  3. DSP 计算   │
                                            │  4. 3σ 剔除    │
                                            │  5. 输出滤波   │
                                            │  6. 基线更新   │
                                            └───────────────┘
```

---

## 2. 文件列表

相对路径从项目根目录 `E:/GitHub_repository/esp32_icm42607/` 出发：

### 2.1 新增文件

| 文件路径 | 用途 |
|----------|------|
| `include/temp_calib_manager.h` | 温度校准管理器头文件（TempCalibData、TempCalibState、API 声明） |
| `src/temp_calib_manager.cpp` | 温度校准管理器实现（上电校准、在线学习、温漂补偿） |
| `include/output_filter.h` | 输出滤波层头文件（OutputFilterState、API 声明） |
| `src/output_filter.cpp` | 输出滤波层实现（EMA + 3σ + 中值 + 报警延迟） |

### 2.2 修改文件

| 文件路径 | 修改内容 |
|----------|----------|
| `include/device_defines.h` | FeatureReportPacket 新增协议版本字段、CSVDataRow 新增温度列 |
| `include/dsp_engine.h` | `dsp_compute_features()` 新增温度参数和温补后零偏参数 |
| `src/dsp_engine.cpp` | 实现 DSP 内部温漂补偿逻辑（零偏减去） |
| `include/baseline_manager.h` | `BaselineData` 新增温度维度字段、`baseline_update()` 新增温度参数 |
| `src/baseline_manager.cpp` | 基线更新感知温度，温度偏移量超阈值时暂停学习 |
| `src/main.ino` | 集成温度采集 → 温补 → 3σ → 输出滤波 → 基线更新全流程 |
| `src/web_server.cpp` | 新增 REST API 端点（温度数据、校准控制、滤波参数） |
| `src/storage_manager.cpp` | CSV 写入增加温度列 |

---

## 3. 数据结构与接口（类图）

```mermaid
classDiagram
    class TempCalibData {
        <<struct>>
        +float bias_x : 上电校准零偏X (g)
        +float bias_y : 上电校准零偏Y (g)
        +float bias_z : 上电校准零偏Z (g)
        +float k1_x : X轴一阶温漂系数 (g/°C)
        +float k1_y : Y轴一阶温漂系数 (g/°C)
        +float k1_z : Z轴一阶温漂系数 (g/°C)
        +float k2_x : X轴二阶温漂系数 (g/°C²)
        +float k2_y : Y轴二阶温漂系数 (g/°C²)
        +float k2_z : Z轴二阶温漂系数 (g/°C²)
        +float ref_temp : 校准参考温度 (°C)
        +float last_temp : 最近一次采样温度 (°C)
        +uint8_t state : TempCalibState 枚举值
        +uint8_t calib_count : 校准尝试次数
        +uint16_t online_samples : 在线学习累计样本数
        +uint32_t calib_timestamp : 校准时间戳 (Unix)
        +uint8_t version : 数据结构版本号
    }

    class TempCalibState {
        <<enumeration>>
        UNCALIBRATED = 0
        CALIBRATING = 1
        VIBRATION_DETECTED = 2
        CALIBRATED = 3
        ONLINE_LEARNING = 4
    }

    class TempCalibManager {
        <<module>>
        +temp_calib_init() void
        +temp_calib_start_poweron() bool
        +temp_calib_get_corrected_bias(float temp, float* bx, float* by, float* bz) void
        +temp_calib_update_online(float temp, float bias_residual_x, float bias_residual_y, float bias_residual_z) void
        +temp_calib_get_data() const TempCalibData*
        +temp_calib_reset() void
        +temp_calib_set_coefficients(float k1[3], float k2[3]) void
        +temp_calib_get_state() TempCalibState
        +temp_calib_is_ready() bool
    }

    class OutputFilterState {
        <<struct>>
        +float ema_value[12] : EMA 平滑后特征值 (12个: 3V+3K+3Ap+3Dp)
        +float sigma_mean[12] : 3σ 均值
        +float sigma_std[12] : 3σ 标准差
        +float ema_alpha : EMA 系数 (默认 0.15)
        +uint16_t sample_count : 已处理样本数
        +uint8_t median_window[12][5] : 中值窗口 (用于特征值时域中值)
        +uint8_t median_idx : 中值窗口写入位置
        +uint8_t alarm_delay_count : 报警延迟计数
        +uint8_t alarm_clear_delay_count : 报警解除延迟计数
        +uint8_t prev_alarm : 上一帧报警状态
    }

    class OutputFilter {
        <<module>>
        +output_filter_init() void
        +output_filter_process(float features[12], uint8_t alarm_in, float* out_features, uint8_t* out_alarm) void
        +output_filter_set_alpha(float alpha) void
        +output_filter_get_alpha() float
        +output_filter_reset() void
        +output_filter_get_state() const OutputFilterState*
    }

    class BaselineData {
        <<struct>>
        +float bl_velocity
        +float bl_kurtosis
        +uint16_t samples
        +uint8_t valid
        +uint8_t enabled
        +float vel_multiplier
        +float kurt_multiplier
        +float bl_temp : 新增 - 基线参考温度 (°C)
        +float temp_tolerance : 新增 - 温度容差 (°C, 默认 5.0)
    }

    class BaselineManager {
        <<module>>
        +baseline_init() void
        +baseline_update(float max_velocity, float max_kurtosis, uint8_t alarm_status, float current_temp) void
        +baseline_get_velocity_threshold() float
        +baseline_get_kurtosis_threshold() float
        +baseline_reset() void
        +baseline_set_multipliers(float vel_mult, float kurt_mult) void
        +baseline_get_data() const BaselineData*
        +baseline_is_valid() bool
        +baseline_set_enabled(bool enabled) void
        +baseline_is_enabled() bool
    }

    class FeatureReportPacket {
        <<struct>>
        +uint32_t header
        +uint8_t cmd
        +uint8_t device_addr
        +uint8_t alarm_status
        +uint8_t battery
        +float x_velocity
        +float y_velocity
        +float z_velocity
        +float x_kurtosis
        +float y_kurtosis
        +float z_kurtosis
        +float x_accel_peak
        +float y_accel_peak
        +float z_accel_peak
        +float x_disp_p2p
        +float y_disp_p2p
        +float z_disp_p2p
        +uint8_t proto_ver : 新增 - 协议版本
    }

    TempCalibManager --> TempCalibData : 管理
    TempCalibManager --> TempCalibState : 状态机
    OutputFilter --> OutputFilterState : 管理
    BaselineManager --> BaselineData : 管理
    BaselineManager ..> TempCalibManager : 依赖温度数据
```

---

## 4. 程序调用流程（时序图）

### 4.1 上电校准流程（含振动检测保护）

```mermaid
sequenceDiagram
    participant MAIN as main.ino (setup)
    participant TCM as temp_calib_manager
    participant SD as sensor_driver
    participant NVS as Preferences (NVS)

    MAIN->>TCM: temp_calib_init()
    TCM->>NVS: 读取 TempCalibData
    NVS-->>TCM: 返回已存储的校准数据或空

    MAIN->>SD: sensor_init() + sensor_wakeup()
    MAIN->>TCM: temp_calib_start_poweron()
    
    Note over TCM: 状态 → CALIBRATING
    
    TCM->>SD: sensor_read_temp()
    SD-->>TCM: 返回当前温度 T_ref
    
    loop 校准采样 (1600样本 @800Hz × 2秒)
        TCM->>SD: sensor_read_accel(&x, &y, &z)
        SD-->>TCM: 返回原始加速度
        TCM->>TCM: 累积三轴加速度求和
    end
    
    TCM->>TCM: 计算三轴均值 bias_x/y/z
    TCM->>TCM: 计算三轴标准差 std_x/y/z
    
    alt 标准差 > 0.005g (振动检测)
        Note over TCM: 状态 → VIBRATION_DETECTED
        TCM->>TCM: calib_count++
        alt calib_count < 3
            TCM->>MAIN: 返回 false (需重试)
            MAIN->>MAIN: delay(5000) 后重试
        else calib_count >= 3
            TCM->>NVS: 读取上次校准数据
            TCM->>TCM: 使用上次 NVS 存储的校准值
            Note over TCM: 状态 → CALIBRATED
        end
    else 标准差 <= 0.005g (静止确认)
        Note over TCM: 状态 → CALIBRATED
        TCM->>TCM: 存储 bias_x/y/z, T_ref, timestamp
        TCM->>NVS: 写入 TempCalibData
    end
    
    MAIN->>SD: sensor_enter_low_power()
```

### 4.2 正常采样 + 温补 + 滤波 + 基线更新流程

```mermaid
sequenceDiagram
    participant WT as web_task (Core 0)
    participant SD as sensor_driver
    participant TCM as temp_calib_manager
    participant DSP as dsp_engine
    participant OF as output_filter
    participant BL as baseline_manager
    participant WS as websocket_broadcast
    participant ST as storage_manager

    Note over WT: 采样窗口开启
    WT->>SD: sensor_wakeup()
    
    Note over WT: 采满一帧 (800Hz × duration)
    WT->>WT: FIFO → accel_x/y/z 缓冲区
    
    WT->>SD: sensor_read_temp()
    SD-->>WT: 返回当前温度 T_now
    
    WT->>TCM: temp_calib_get_corrected_bias(T_now, &bx, &by, &bz)
    TCM->>TCM: bias_corr = bias_base + k1*(T-T_ref) + k2*(T-T_ref)²
    TCM-->>WT: 返回温补后零偏 bx, by, bz
    
    WT->>DSP: dsp_compute_features(accel_x/y/z, len, rate, &bx, &by, &bz, ...)
    DSP->>DSP: 各轴减去温补零偏 → HPF → 积分 → RMS/Kurt/Peak/P2P
    DSP-->>WT: 返回原始特征值 (12个)
    
    WT->>DSP: dsp_evaluate_alarm(v, k, ...)
    DSP-->>WT: 返回原始报警状态 alarm_raw
    
    WT->>OF: output_filter_process(features[12], alarm_raw, &out_features, &out_alarm)
    OF->>OF: 3σ 异常值剔除
    OF->>OF: EMA 平滑 (α=0.15)
    OF->>OF: 报警延迟 (连续2帧确认)
    OF-->>WT: 返回滤波后特征值 + 延迟报警
    
    WT->>BL: baseline_update(max_v, max_k, out_alarm, T_now)
    BL->>BL: if alarm==NORMAL && |T_now - bl_temp| < temp_tolerance → 学习
    BL->>BL: else → 跳过学习
    
    WT->>WS: websocket_broadcast_feature(report)
    WT->>ST: storage_write_csv_row(row) // 含温度列
```

---

## 5. 任务列表

### Task 1: 温度采集集成

| 属性 | 内容 |
|------|------|
| **Task ID** | T01 |
| **优先级** | P0 |
| **依赖** | 无 |
| **源文件** | `src/main.ino`, `include/device_defines.h`, `src/storage_manager.cpp` |

**子步骤：**

| 步骤 | 输入 | 操作 | 输出 | 验证标准 |
|------|------|------|------|----------|
| 1.1 | `sensor_read_temp()` 已存在 | 在 web_task 采样窗口开启后、FIFO 读取前调用 `sensor_read_temp()`，存储到局部变量 `g_current_temp` | 全局温度变量可被后续模块读取 | Serial 打印温度值在合理范围 (-40°C ~ 85°C) |
| 1.2 | `FeatureReportPacket` 53 字节 | 修改 `FeatureReportPacket`：将 `battery` 字段复用低 7 位为 battery，高 1 位新增为 `proto_ver`（0=v1无温补, 1=v2有温补）；同时将温度值通过独立 JSON API `/api/temperature` 推送 | 协议版本标识 + 温度 JSON API | WebSocket 客户端可区分新旧协议 |
| 1.3 | `CSVDataRow` 结构体 | 新增 `float temperature` 字段到 `CSVDataRow`；修改 `storage_write_csv_row()` 格式化字符串增加 `%.1f` 温度列 | CSV 文件含温度列 | CSV 首行 header 更新，数据行末尾含温度 |
| 1.4 | 无 | 新增 `float g_current_temp` 全局变量声明于 `device_defines.h`，extern 引用 | 全局温度变量 | 编译通过 |

---

### Task 2: 温度校准管理器

| 属性 | 内容 |
|------|------|
| **Task ID** | T02 |
| **优先级** | P0 |
| **依赖** | T01 |
| **源文件** | `include/temp_calib_manager.h`, `src/temp_calib_manager.cpp` |

**子步骤：**

| 步骤 | 输入 | 操作 | 输出 | 验证标准 |
|------|------|------|------|----------|
| 2.1 | TempCalibData 结构体定义 | 在 `temp_calib_manager.h` 中定义 `TempCalibData`（含 bias_xyz, k1_xyz, k2_xyz, ref_temp, state, calib_count, online_samples, calib_timestamp, version）和 `TempCalibState` 枚举 | 头文件完整 | 编译通过 |
| 2.2 | NVS "vibe-calib" namespace | 实现 `temp_calib_init()`：打开 Preferences "vibe-calib"，读取已存储的 TempCalibData 或初始化默认值（k1=-0.005g/°C 对应 -0.5mg/°C，k2=0） | 初始化完成 | 上电 Serial 打印校准状态 |
| 2.3 | sensor_read_accel, sensor_read_temp | 实现 `temp_calib_start_poweron()`：采集 1600 样本，计算三轴均值和标准差；标准差 > 0.005g 则标记 VIBRATION_DETECTED 并返回 false；否则存储零偏和参考温度，状态转 CALIBRATED | 校准结果 | 静止时校准成功，振动时返回 false |
| 2.4 | 温度 T, 校准数据 | 实现 `temp_calib_get_corrected_bias(float temp, float* bx, float* by, float* bz)`：bias_corr = bias_base + k1*(T-T_ref) + k2*(T-T_ref)² | 温补后零偏 | 温度变化 10°C 时零偏修正量约 5mg |
| 2.5 | 运行期 (T, bias_residual) 数据对 | 实现 `temp_calib_update_online()`：仅在 CALIBRATED/ONLINE_LEARNING 状态且非报警时，用 EMA(α=0.01) 缓慢更新 k1 系数；累积 100 样本后标记 ONLINE_LEARNING | 在线学习更新 | 长期运行后 k1 逐渐趋近个体真值 |
| 2.6 | TempCalibData | 实现 `temp_calib_get_data()`, `temp_calib_reset()`, `temp_calib_set_coefficients()`, `temp_calib_get_state()`, `temp_calib_is_ready()` 辅助函数 | API 完整 | 编译通过 |
| 2.7 | main.ino setup() | 在 `setup()` 中 sensor_init() 之后调用 `temp_calib_init()` + `temp_calib_start_poweron()`（含重试逻辑：最多 3 次，间隔 5 秒） | 集成到启动流程 | 上电 Serial 日志可见校准过程 |

---

### Task 3: DSP 温漂补偿 + 3σ 离群值剔除

| 属性 | 内容 |
|------|------|
| **Task ID** | T03 |
| **优先级** | P0 |
| **依赖** | T01, T02 |
| **源文件** | `include/dsp_engine.h`, `src/dsp_engine.cpp`, `include/output_filter.h`, `src/output_filter.cpp` |

**子步骤：**

| 步骤 | 输入 | 操作 | 输出 | 验证标准 |
|------|------|------|------|----------|
| 3.1 | dsp_compute_features() 现有签名 | 修改签名增加 `const float *bias_x, const float *bias_y, const float *bias_z` 参数（温补后零偏）| API 签名更新 | 编译通过（调用处需同步修改） |
| 3.2 | 原始 accel 数据 + 零偏 | 在 `dsp_compute_features()` 内部，HPF 之前先减去温补零偏：`accel_x[i] -= *bias_x`（同理 Y/Z） | 零偏去除 | 静止时速度 RMS 接近 0 |
| 3.3 | OutputFilterState 结构体 | 在 `output_filter.h` 中定义 `OutputFilterState`（ema_value[12], sigma_mean[12], sigma_std[12], ema_alpha, sample_count, alarm_delay 相关字段） | 头文件完整 | 编译通过 |
| 3.4 | DSP 输出特征值 | 实现 `output_filter_init()`：初始化 EMA 系数 α=0.15，3σ 统计量清零 | 初始化完成 | 首次调用返回原始值 |
| 3.5 | 12 维特征值 + 报警 | 实现 `output_filter_process()`：① 3σ 检查——若 |value-μ| > 3σ 则用 μ 替代；② EMA 平滑——smoothed = α×new + (1-α)×old；③ 更新 μ 和 σ（Welford 在线算法）；④ 报警延迟——连续 2 帧报警才输出报警，连续 3 帧解除才清除报警 | 滤波后特征值 + 延迟报警 | 连续抖动数据被平滑，偶发毛刺被剔除 |
| 3.6 | 无 | 实现 `output_filter_set_alpha()`, `output_filter_reset()`, `output_filter_get_state()` 辅助函数 | API 完整 | 编译通过 |

---

### Task 4: 输出滤波层完善

| 属性 | 内容 |
|------|------|
| **Task ID** | T04 |
| **优先级** | P1 |
| **依赖** | T03 |
| **源文件** | `src/output_filter.cpp`, `include/output_filter.h` |

**子步骤：**

| 步骤 | 输入 | 操作 | 输出 | 验证标准 |
|------|------|------|------|----------|
| 4.1 | 报警状态时序 | 实现报警延迟确认机制：维护 `alarm_delay_count` 和 `alarm_clear_delay_count`；报警需连续 2 帧确认，解除需连续 3 帧确认 | 报警延迟输出 | 偶发单帧超标不触发报警 |
| 4.2 | EMA 输出时序 | 实现中值滤波作为 EMA 后处理：对最近 5 个 EMA 输出取中值，消除 EMA 对阶跃信号的过冲 | 中值平滑输出 | 阶跃变化时无过冲 |
| 4.3 | 滤波参数 | 实现滤波参数运行时可调：`output_filter_set_alpha()` 已有；新增 `output_filter_set_alarm_delay(uint8_t confirm, uint8_t clear)` | 参数可调 | API 调用后行为变更 |

---

### Task 5: 基线温度感知升级

| 属性 | 内容 |
|------|------|
| **Task ID** | T05 |
| **优先级** | P1 |
| **依赖** | T01 |
| **源文件** | `include/baseline_manager.h`, `src/baseline_manager.cpp` |

**子步骤：**

| 步骤 | 输入 | 操作 | 输出 | 验证标准 |
|------|------|------|------|----------|
| 5.1 | BaselineData 结构体 | 新增 `float bl_temp`（基线参考温度）和 `float temp_tolerance`（温度容差，默认 5.0°C）字段 | 结构体更新 | NVS 存储兼容（version 字段区分） |
| 5.2 | baseline_update() | 修改签名增加 `float current_temp` 参数；仅在 alarm==NORMAL 且 |current_temp - bl_temp| < temp_tolerance 时学习；bl_temp 用 EMA 缓慢追踪 | 温度感知基线 | 温度偏离基线温度 > 5°C 时不学习 |
| 5.3 | baseline_init() | 从 NVS 加载时兼容旧版 BaselineData（无温度字段时用默认值 bl_temp=25.0, temp_tolerance=5.0）| 向后兼容 | 升级固件后旧 NVS 数据不崩溃 |
| 5.4 | baseline_update() | 每次 EMA 更新时同步更新 bl_temp：`bl_temp = 0.01 * current_temp + 0.99 * bl_temp` | 基线温度追踪 | 基线温度缓慢跟随环境温度 |

---

### Task 6: NVS 持久化 + Web API + 协议升级

| 属性 | 内容 |
|------|------|
| **Task ID** | T06 |
| **优先级** | P1 |
| **依赖** | T02, T03, T04 |
| **源文件** | `src/web_server.cpp`, `include/device_defines.h` |

**子步骤：**

| 步骤 | 输入 | 操作 | 输出 | 验证标准 |
|------|------|------|------|----------|
| 6.1 | TempCalibData | 新增 `GET /api/temperature` 返回当前温度 + 校准状态 JSON | 温度 API | curl 返回 `{"temp":25.3,"state":"CALIBRATED","ref_temp":24.8}` |
| 6.2 | temp_calib_manager | 新增 `POST /api/calibrate` 触发手动校准（需管理员密码验证） | 校准 API | curl POST 后校准执行 |
| 6.3 | OutputFilterState | 新增 `GET /api/filter/params` 返回滤波参数；`POST /api/filter/params` 设置 α 和报警延迟 | 滤波参数 API | 参数可读写 |
| 6.4 | TempCalibData | 新增 `GET /api/calib/data` 返回校准数据（k1/k2/ref_temp 等）；`POST /api/calib/coefficients` 手动设置温漂系数 | 校准数据 API | 系数可读写 |
| 6.5 | FeatureReportPacket | 修改 `battery` 字段：低 7 位保留 battery，最高位作为 `proto_ver` 标识 | 协议版本标识 | 旧客户端 battery 值域 0-127 仍有效 |
| 6.6 | WebSocket 广播 | 新增 JSON 类型 WebSocket 消息：温度数据、校准状态变更事件（与二进制 FeatureReportPacket 并存） | 温度推送 | 前端可接收温度数据 |

---

### Task 7: 前端 UI

| 属性 | 内容 |
|------|------|
| **Task ID** | T07 |
| **优先级** | P2 |
| **依赖** | T06 |
| **源文件** | `src/web_server.cpp` (内嵌 HTML), `data/index.html` |

**子步骤：**

| 步骤 | 输入 | 操作 | 输出 | 验证标准 |
|------|------|------|------|----------|
| 7.1 | /api/temperature | 在仪表板新增温度显示卡片（当前温度 + 校准状态指示灯） | 温度 UI | 页面可见温度值和状态颜色 |
| 7.2 | /api/calibrate | 新增"手动校准"按钮（需输入管理员密码），点击后显示校准进度 | 校准 UI | 点击按钮触发校准并显示结果 |
| 7.3 | /api/filter/params | 新增 α 滑块（0.05~0.5）和报警延迟设置 | 滤波参数 UI | 滑块可调且实时生效 |
| 7.4 | /api/calib/data | 新增"校准信息"页面显示 k1/k2/ref_temp/在线学习状态 | 校准详情 UI | 页面可见校准系数 |
| 7.5 | WebSocket 温度消息 | 前端 WebSocket 解析新增的 JSON 温度消息，实时更新温度显示 | 实时温度 | 温度变化时页面自动更新 |

---

### Task 8: 集成验证 + 自检

| 属性 | 内容 |
|------|------|
| **Task ID** | T08 |
| **优先级** | P2 |
| **依赖** | T05, T06, T07 |
| **源文件** | `src/main.ino`, 所有模块 |

**子步骤：**

| 步骤 | 输入 | 操作 | 输出 | 验证标准 |
|------|------|------|------|----------|
| 8.1 | 完整代码 | 在 main.ino web_task 中串联完整流程：温度采集 → temp_calib_get_corrected_bias → dsp_compute_features(含零偏) → output_filter_process → baseline_update(含温度) → 广播+存储 | 端到端流程 | 采样周期内无 crash，Serial 日志完整 |
| 8.2 | 上电校准流程 | 验证：静止上电校准成功 / 振动上电校准失败后使用 NVS 旧值 / 三次失败后使用默认值 | 校准保护 | 各场景行为正确 |
| 8.3 | 温补效果 | 对比：同一静止设备，温度变化前后，温补开启/关闭时速度 RMS 差异 | 温补精度 | 温补后温度漂移 < 1mg/°C 残余 |
| 8.4 | 输出滤波效果 | 对比：滤波前后连续 10 帧数据的变异系数 (CV) | 稳定性 | CV 降低 > 50% |
| 8.5 | 基线温度感知 | 验证：温度偏离 bl_temp > 5°C 时不学习，回归后恢复学习 | 基线保护 | 高温时不误学 |
| 8.6 | 内存预算 | 编译后检查：新增模块 RAM 使用 < 2KB, Flash 使用 < 8KB | 内存报告 | 预算内 |
| 8.7 | NVS 兼容性 | 从旧固件升级后，旧 NVS 数据正常加载，不崩溃 | 升级兼容 | 无异常 |
| 8.8 | Web API 全量测试 | curl 测试所有新增 API 端点的正常/异常输入 | API 测试 | 所有端点响应正确 |

---

## 6. 依赖包列表

无新增依赖。所有功能基于已有库实现：

```
- Arduino (内置): Preferences (NVS), SPI, Wire
- ESP-IDF (内置): esp_system, esp_timer, nvs_flash
- ESPAsyncWebServer-esphome @ ^3.1.0 (已有): Web API
- AsyncTCP-esphome @ ^1.2.1 (已有): WebSocket
- ArduinoJson @ ^7.0.4 (已有): JSON 序列化
```

---

## 7. 共享知识（跨文件约定）

### 7.1 NVS Namespace 约定

| Namespace | 用途 | Key | 数据类型 |
|-----------|------|-----|----------|
| `vibe-config` | 设备配置 | 已有 | DeviceConfig |
| `vibe-baseline` | 基线数据 | `"bl"` | BaselineData |
| `vibe-calib` | 温度校准 | `"tcd"` | TempCalibData |

### 7.2 温度校准系数存储格式

```
TempCalibData (40 字节, packed):
  bias_x/y/z      : float × 3 = 12B   (上电零偏, g)
  k1_x/y/z        : float × 3 = 12B   (一阶温漂系数, g/°C)
  k2_x/y/z        : float × 3 = 12B   (二阶温漂系数, g/°C²)
  ref_temp         : float     = 4B    (校准参考温度, °C)
  last_temp        : float     = 4B    (最近采样温度, °C)
  state            : uint8_t   = 1B    (TempCalibState 枚举)
  calib_count      : uint8_t   = 1B    (校准尝试次数)
  online_samples   : uint16_t  = 2B    (在线学习样本数)
  calib_timestamp  : uint32_t  = 4B    (校准时间 Unix)
  version          : uint8_t   = 1B    (数据版本, 当前=1)
  ──────────────────────────────────
  总计: 53 字节
```

### 7.3 FeatureReportPacket 协议版本兼容策略

- **v1 (proto_ver=0)**: 旧协议，battery 字段 0-100
- **v2 (proto_ver=1)**: 新协议，`battery` 字段低 7 位为电量 (0-127)，最高位固定为 1
- 旧客户端读取 battery 时最高位为 0（v1）或 1（v2），可判断协议版本
- 温度数据通过独立 JSON WebSocket 消息推送，不修改二进制包结构
- **原则：二进制包大小保持 53 字节不变，新数据走 JSON 通道**

### 7.4 内存预算明细

| 模块 | RAM (静态) | Flash (代码) |
|------|-----------|-------------|
| TempCalibData (全局) | 53 B | — |
| OutputFilterState (全局) | ~360 B (12×3 floats + 窗口) | — |
| temp_calib_manager 代码 | — | ~3 KB |
| output_filter 代码 | — | ~2 KB |
| NVS 兼容逻辑 | — | ~0.5 KB |
| Web API 新增端点 | — | ~2 KB |
| **总计** | **~413 B** | **~7.5 KB** |

### 7.5 温补公式

```
bias_corrected(T) = bias_base + k1 × (T - T_ref) + k2 × (T - T_ref)²

默认经验值：
  k1 = -0.005 g/°C  (即 -0.5 mg/°C, ICM-42607 典型值)
  k2 = 0.0 g/°C²    (二阶项默认为 0, 在线学习后可非零)

加速度修正：
  accel_x_corrected[i] = accel_x[i] - bias_corrected_x(T)
```

### 7.6 上电校准振动检测阈值

```
振动判定标准差阈值: 0.005 g (即 5 mg)

判定逻辑：
  std_x = sqrt(Σ(ax - mean_x)² / N)
  如果 std_x > 0.005 || std_y > 0.005 || std_z > 0.005 → 振动中

重试策略：
  最多 3 次校准尝试，间隔 5 秒
  3 次失败后使用 NVS 存储的上次校准值
  无 NVS 数据时使用默认零偏 (0, 0, 1g)
```

### 7.7 在线学习约束

- 仅在 `alarm_status == NORMAL` 且 `TempCalibState == CALIBRATED` 时学习
- 学习内容：根据当前温度下的残余零偏偏差，用 EMA(α=0.01) 微调 k1
- 在线学习不改变 bias_base（上电校准值），只微调温度系数
- 至少 100 个在线样本后 k1 变化才持久化到 NVS

---

## 8. 任务依赖图

```mermaid
graph TD
    T01[T01: 温度采集集成] --> T02[T02: 温度校准管理器]
    T01 --> T05[T05: 基线温度感知升级]
    T02 --> T03[T03: DSP温漂补偿 + 3σ]
    T03 --> T04[T04: 输出滤波层完善]
    T02 --> T06[T06: NVS + API + 协议]
    T03 --> T06
    T04 --> T06
    T06 --> T07[T07: 前端 UI]
    T05 --> T08[T08: 集成验证]
    T06 --> T08
    T07 --> T08
```

---

## 9. 待明确事项

| # | 问题 | 默认假设 | 影响范围 |
|---|------|----------|----------|
| 1 | 上电校准重试间隔是否 5 秒合适？设备振动通常持续多久？ | 5 秒间隔，3 次重试 | temp_calib_manager, main.ino |
| 2 | 在线学习 k1 的 EMA α=0.01 是否太保守？是否需要更快收敛？ | α=0.01（约 300 样本收敛 95%，即 5 小时） | temp_calib_manager |
| 3 | 温度容差 5°C 是否合适？工业现场昼夜温差可能 > 10°C | 5°C 容差，可调 | baseline_manager |
| 4 | 前端温度显示是否需要温度趋势图（最近 24 小时）？ | 先做实时值，趋势图作为后续迭代 | web_server.cpp, index.html |
| 5 | 是否需要支持多个温度校准点（手动输入不同温度下的零偏值）？ | 先只支持上电自动校准 + 在线学习，手动多点标定作为产品化迭代 | temp_calib_manager |
| 6 | FeatureReportPacket 中 battery 字段复用方案是否可接受？旧客户端电量显示可能异常 | 旧客户端 battery 范围 0-100，新协议最高位为 1 时 battery=128+电量，旧客户端可能显示异常 | device_defines.h, web_server.cpp |
