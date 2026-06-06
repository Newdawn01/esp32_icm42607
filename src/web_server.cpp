/**
 * @file web_server.cpp
 * @brief Web 服务器模块实现
 * @version 2.0
 */

#include "web_server.h"
#include "sensor_driver.h"
#include "config_manager.h"
#include "storage_manager.h"
#include "baseline_manager.h"
#include "temp_calib_manager.h"
#include "time_sync.h"
#include "auto_version.h"
#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>

// 波形采集：外部声明（main.ino 中定义）
extern volatile bool g_sampling_active;

static const char *TAG = "WEB";

// 配网完成标志：首次连接 WiFi 后显示"配置完成"页面
static bool g_setup_complete = false;

// Web 服务器实例
static AsyncWebServer *server = NULL;
static AsyncWebSocket *ws = NULL;

// =====================================================
// WebSocket 事件处理
// =====================================================

static void on_ws_event(AsyncWebSocket *server, AsyncWebSocketClient *client,
                        AwsEventType type, void *arg, uint8_t *data, size_t len) {
    switch (type) {
        case WS_EVT_CONNECT:
            Serial.printf("[%s] WebSocket 客户端连接: %u\n", TAG, client->id());
            break;

        case WS_EVT_DISCONNECT:
            Serial.printf("[%s] WebSocket 客户端断开: %u\n", TAG, client->id());
            break;

        case WS_EVT_DATA: {
            // 处理二进制数据
            if (len >= 17 && data) {
                // 检查魔数
                uint32_t header;
                memcpy(&header, data, 4);

                if (header == MAGIC_DOWNLINK) {
                    // 解析控制指令
                    ControlCommandPacket cmd;
                    memcpy(&cmd, data, sizeof(ControlCommandPacket));
                    handle_control_command(&cmd);
                }
            }

            // 处理文本数据（时间注入）
            if (len > 0 && data[0] == '{') {
                // JSON 格式
                JsonDocument doc;
                DeserializationError error = deserializeJson(doc, data, len);

                if (!error && !doc["epoch_time"].isNull()) {
                    uint32_t epoch_time = doc["epoch_time"];
                    time_inject_from_websocket(epoch_time);
                }
            }
            break;
        }

        default:
            break;
    }
}

// =====================================================
// HTTP 请求处理
// =====================================================

static void handle_get_realtime(AsyncWebServerRequest *request) {
    // 返回当前加速度值（JSON）
    float ax, ay, az;
    sensor_read_accel(&ax, &ay, &az);

    JsonDocument doc;
    doc["device_addr"] = g_config.device_address;
    doc["velocity_threshold"] = g_config.velocity_threshold;
    doc["kurtosis_threshold"] = g_config.kurtosis_threshold;
    doc["time_valid"] = g_config.time_valid;
    doc["battery"] = 100;
    doc["ax"] = ax;
    doc["ay"] = ay;
    doc["az"] = az;

    String response;
    serializeJson(doc, response);
    request->send(200, "application/json", response);
}

static void handle_get_history(AsyncWebServerRequest *request) {
    // 解析 hours 参数（默认 72 = 3 天）
    int hours = 72;
    if (request->hasParam("hours")) {
        hours = atoi(request->getParam("hours")->value().c_str());
        if (hours < 1) hours = 1;
        if (hours > 168) hours = 168;  // 最多 7 天
    }

    // 流式传输历史数据，避免大缓冲区
    AsyncResponseStream *response = request->beginResponseStream("text/csv");
    response->addHeader("Cache-Control", "no-cache");

    // CSV 头
    response->print("timestamp,x_velocity,x_kurtosis,x_accel_peak,x_disp_p2p,y_velocity,y_kurtosis,y_accel_peak,y_disp_p2p,z_velocity,z_kurtosis,z_accel_peak,z_disp_p2p,alarm_status,temperature\n");

    // 计算需要读取的天数（每分钟一条，每天约 1440 条）
    int max_days = (hours + 23) / 24;  // 向上取整
    storage_stream_history(response, max_days, hours);

    request->send(response);
}

// /api/config POST — 两阶段处理：onBody 缓存数据，onRequest 解析并响应
static uint8_t *config_body_buf = NULL;
static size_t config_body_len = 0;

static void handle_config_body(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) {
    if (index == 0) {
        if (config_body_buf) { free(config_body_buf); config_body_buf = NULL; }
        config_body_len = 0;
        if (total > 0 && total < 4096) {
            config_body_buf = (uint8_t *)malloc(total);
        }
    }
    if (config_body_buf && (index + len <= 4096)) {
        memcpy(config_body_buf + index, data, len);
        config_body_len = index + len;
    }
}

static void handle_post_config(AsyncWebServerRequest *request) {
    if (!config_body_buf || config_body_len == 0) {
        request->send(400, "application/json", "{\"error\":\"empty body\"}");
        return;
    }

    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, config_body_buf, config_body_len);
    free(config_body_buf); config_body_buf = NULL; config_body_len = 0;

    if (error) {
        request->send(400, "application/json", "{\"error\":\"JSON parse error\"}");
        return;
    }

    // 更新配置
    if (!doc["velocity_threshold"].isNull()) {
        g_config.velocity_threshold = doc["velocity_threshold"];
    }
    if (!doc["kurtosis_threshold"].isNull()) {
        g_config.kurtosis_threshold = doc["kurtosis_threshold"];
    }
    if (!doc["accel_fs"].isNull()) {
        g_config.accel_fs = doc["accel_fs"];
    }
    if (!doc["gyro_fs"].isNull()) {
        g_config.gyro_fs = doc["gyro_fs"];
    }
    if (!doc["accel_odr"].isNull()) {
        g_config.accel_odr = doc["accel_odr"];
    }
    if (!doc["gyro_odr"].isNull()) {
        g_config.gyro_odr = doc["gyro_odr"];
    }
    if (!doc["sample_duration_sec"].isNull()) {
        g_config.sample_duration_sec = doc["sample_duration_sec"];
    }
    if (!doc["sample_interval_min"].isNull()) {
        g_config.sample_interval_min = doc["sample_interval_min"];
    }

    // 管理员密码修改（需要旧密码验证）
    if (!doc["new_password"].isNull()) {
        uint32_t old_pwd = doc["old_password"] | 0;
        uint32_t new_pwd = doc["new_password"];
        if (old_pwd == g_config.admin_password && new_pwd >= 100000 && new_pwd <= 999999) {
            g_config.admin_password = new_pwd;
            Serial.printf("[WEB] 管理员密码已修改\n");
        } else {
            request->send(403, "application/json", "{\"error\":\"旧密码错误或新密码格式不对\"}");
            return;
        }
    }

    // 保存配置
    config_save();

    // 如果传感器参数变了，立即同步到硬件（仅在非采样时生效）
    if (!g_sampling_active) {
        sensor_configure(g_config.accel_fs, g_config.gyro_fs,
                         g_config.accel_odr, g_config.gyro_odr);
        Serial.printf("[WEB] 传感器参数已同步: ODR=0x%02X FS=0x%02X\n",
                      g_config.accel_odr, g_config.accel_fs);
    }

    request->send(200, "application/json", "{\"status\":\"ok\"}");
}

static void handle_get_status(AsyncWebServerRequest *request) {
    JsonDocument doc;

    // 设备信息
    doc["firmware_version"] = FW_VERSION;
    doc["firmware_commit"] = FW_COMMIT;
    doc["firmware_build"] = FW_BUILD_TIME;
    doc["device_addr"] = g_config.device_address;
    doc["wifi_ssid"] = g_config.ssid;
    doc["wifi_rssi"] = WiFi.RSSI();
    doc["ip"] = WiFi.localIP().toString();

    // 传感器配置
    doc["accel_fs"] = g_config.accel_fs;
    doc["gyro_fs"] = g_config.gyro_fs;
    doc["accel_odr"] = g_config.accel_odr;
    doc["gyro_odr"] = g_config.gyro_odr;

    // 阈值
    doc["velocity_threshold"] = g_config.velocity_threshold;
    doc["kurtosis_threshold"] = g_config.kurtosis_threshold;

    // 时间状态
    doc["time_valid"] = g_config.time_valid;

    // 基线状态
    doc["baseline_valid"] = baseline_is_valid();
    doc["baseline_samples"] = baseline_get_data()->samples;
    doc["baseline_velocity"] = baseline_get_data()->bl_velocity;
    doc["baseline_kurtosis"] = baseline_get_data()->bl_kurtosis;

    // 传感器温度（最近一次采样温度）
    doc["temperature"] = baseline_get_last_temperature();

    // 存储状态
    size_t total_kb, used_kb;
    storage_get_usage(&total_kb, &used_kb);
    doc["storage_total_kb"] = total_kb;
    doc["storage_used_kb"] = used_kb;

    String response;
    serializeJson(doc, response);
    request->send(200, "application/json", response);
}

static void handle_get_scan(AsyncWebServerRequest *request) {
    // 扫描 WiFi 网络
    int n = WiFi.scanComplete();
    if (n == -2) {
        WiFi.scanNetworks(true);
        request->send(200, "application/json", "{\"status\":\"scanning\"}");
    } else if (n > 0) {
        JsonDocument doc;
        JsonArray networks = doc["networks"].to<JsonArray>();

        for (int i = 0; i < n; i++) {
            JsonObject net = networks.add<JsonObject>();
            net["ssid"] = WiFi.SSID(i);
            net["rssi"] = WiFi.RSSI(i);
            net["encryption"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
        }

        String response;
        serializeJson(doc, response);
        request->send(200, "application/json", response);
        WiFi.scanDelete();
    } else {
        request->send(200, "application/json", "[]");
    }
}

static void handle_post_wifi(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) {
    Serial.printf("[%s] handle_post_wifi called, len=%zu\n", TAG, len);

    // 兼容两种格式: JSON 和 application/x-www-form-urlencoded
    String ssid_str, pass_str;

    if (request->hasParam("ssid", true)) {
        // 表单格式
        ssid_str = request->getParam("ssid", true)->value();
        pass_str = request->hasParam("password", true) ? request->getParam("password", true)->value() : "";
        Serial.printf("[%s] Form format: SSID=[%s]\n", TAG, ssid_str.c_str());
    } else {
        // JSON 格式
        JsonDocument doc;
        DeserializationError error = deserializeJson(doc, data, len);
        if (error) {
            Serial.printf("[%s] JSON parse error: %s\n", TAG, error.c_str());
            request->send(400, "text/plain", "JSON 解析错误");
            return;
        }
        if (doc["ssid"].isNull()) {
            request->send(400, "text/plain", "缺少 ssid");
            return;
        }
        ssid_str = (const char *)doc["ssid"];
        pass_str = doc["password"] | "";
        Serial.printf("[%s] JSON format: SSID=[%s]\n", TAG, ssid_str.c_str());
    }

    strlcpy(g_config.ssid, ssid_str.c_str(), sizeof(g_config.ssid));
    strlcpy(g_config.password, pass_str.c_str(), sizeof(g_config.password));
    config_save();
    Serial.printf("[%s] WiFi config saved to NVS\n", TAG);

    request->send(200, "text/plain", "OK");

    delay(500);
    ESP.restart();
}

// =====================================================
// OTA 固件升级
// =====================================================
static size_t ota_written = 0;

static void handle_get_ota(AsyncWebServerRequest *request) {
    String html = R"(
<!DOCTYPE html>
<html>
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>OTA 升级</title>
    <style>
        body { font-family: Arial, sans-serif; max-width: 500px; margin: 40px auto; padding: 20px; background: #f5f7fa; }
        h1 { color: #1a1a2e; font-size: 20px; }
        .card { background: #fff; border-radius: 12px; padding: 24px; border: 1px solid #e8ecf1; margin-bottom: 16px; }
        .warn { background: #fff3cd; border-left: 4px solid #ffc107; padding: 12px; border-radius: 4px; font-size: 13px; margin-bottom: 16px; }
        .info { background: #e8f4f8; border-left: 4px solid #2196F3; padding: 12px; border-radius: 4px; font-size: 13px; margin-bottom: 16px; }
        .ok { background: #d4edda; border-left: 4px solid #28a745; padding: 12px; border-radius: 4px; font-size: 13px; display: none; }
        .err { background: #f8d7da; border-left: 4px solid #dc3545; padding: 12px; border-radius: 4px; font-size: 13px; display: none; }
        input[type=file] { margin: 10px 0; }
        button { width: 100%; padding: 12px; background: #0066cc; color: white; border: none; border-radius: 8px; cursor: pointer; font-size: 15px; margin-top: 10px; }
        button:hover { background: #0055aa; }
        button:disabled { background: #999; cursor: not-allowed; }
        .progress { width: 100%; height: 20px; background: #e8ecf1; border-radius: 10px; overflow: hidden; margin: 10px 0; display: none; }
        .progress-bar { height: 100%; background: #0066cc; width: 0%; transition: width 0.3s; text-align: center; color: #fff; font-size: 11px; line-height: 20px; }
        .back { display: inline-block; margin-bottom: 16px; color: #0066cc; text-decoration: none; font-size: 14px; }
        .back:hover { text-decoration: underline; }
        h2 { font-size: 16px; color: #1a1a2e; margin-bottom: 12px; }
    </style>
</head>
<body>
    <a class="back" href="/">← 返回主页</a>
    <h1> OTA 升级</h1>
    <div class="card">
        <h2>📦 固件升级</h2>
        <div class="warn"><b>注意：</b>升级过程中请勿断电或关闭页面。</div>
        <form id="otaForm">
            <input type="file" id="firmware" accept=".bin" required>
            <div class="progress" id="progress"><div class="progress-bar" id="bar">0%</div></div>
            <button type="submit" id="btn">上传固件</button>
        </form>
        <div class="ok" id="ok">✅ 固件升级成功！设备正在重启...</div>
        <div class="err" id="err">❌ 升级失败</div>
    </div>
    <script>
        document.getElementById('otaForm').onsubmit = async (e) => {
            e.preventDefault();
            const file = document.getElementById('firmware').files[0];
            if (!file) return;
            const btn = document.getElementById('btn');
            const progress = document.getElementById('progress');
            const bar = document.getElementById('bar');
            const okDiv = document.getElementById('ok');
            const errDiv = document.getElementById('err');
            btn.disabled = true; btn.textContent = '上传中...';
            progress.style.display = 'block'; okDiv.style.display = 'none'; errDiv.style.display = 'none';
            const xhr = new XMLHttpRequest();
            xhr.open('POST', '/api/ota', true);
            xhr.upload.onprogress = (ev) => {
                if (ev.lengthComputable) {
                    const pct = Math.round(ev.loaded / ev.total * 100);
                    bar.style.width = pct + '%'; bar.textContent = pct + '%';
                }
            };
            xhr.onload = () => {
                if (xhr.status === 200) { okDiv.style.display = 'block'; btn.textContent = '完成'; }
                else { errDiv.style.display = 'block'; errDiv.textContent = '❌ ' + xhr.responseText; btn.disabled = false; btn.textContent = '重试'; }
            };
            xhr.onerror = () => { errDiv.style.display = 'block'; btn.disabled = false; btn.textContent = '重试'; };
            const formData = new FormData();
            formData.append('file', file);
            xhr.send(formData);
        };
    </script>
</body>
</html>
    )";
    request->send(200, "text/html", html);
}

static esp_ota_handle_t ota_handle = 0;
static const esp_partition_t *ota_partition = NULL;
static uint8_t *ota_buf = NULL;
static size_t ota_buf_len = 0;
static size_t ota_buf_cap = 0;

static void handle_ota_upload(AsyncWebServerRequest *request, String filename, size_t index,
                               uint8_t *data, size_t len, bool final) {
    if (!index) {
        // 新上传开始 — 选择下一个 OTA 分区
        ota_written = 0;
        ota_partition = esp_ota_get_next_update_partition(NULL);
        if (!ota_partition) {
            Serial.printf("[OTA] 无法找到下一个 OTA 分区\n");
            request->send(500, "text/plain", "无可用 OTA 分区");
            return;
        }
        Serial.printf("[OTA] 目标分区: %s (offset 0x%08X)\n",
                      ota_partition->label, ota_partition->address);
        if (esp_ota_begin(ota_partition, OTA_SIZE_UNKNOWN, &ota_handle) != ESP_OK) {
            Serial.printf("[OTA] esp_ota_begin 失败\n");
            request->send(500, "text/plain", "OTA 初始化失败");
            return;
        }
        // 分配内存缓冲区（最大 1.5MB，固件约 900KB）
        if (ota_buf) free(ota_buf);
        ota_buf_cap = 1536 * 1024;
        ota_buf = (uint8_t *)malloc(ota_buf_cap);
        if (!ota_buf) {
            Serial.printf("[OTA] 内存分配失败\n");
            request->send(500, "text/plain", "内存不足");
            return;
        }
        ota_buf_len = 0;
        Serial.printf("[OTA] 开始接收固件: %s\n", filename.c_str());
    }

    // 追加到内存缓冲区
    if (ota_buf && (ota_buf_len + len <= ota_buf_cap)) {
        memcpy(ota_buf + ota_buf_len, data, len);
        ota_buf_len += len;
    }

    if (final) {
        // 一次性写入 OTA 分区
        Serial.printf("[OTA] 接收完成: %u bytes，写入分区...\n", ota_buf_len);
        esp_err_t err = esp_ota_write(ota_handle, ota_buf, ota_buf_len);
        free(ota_buf); ota_buf = NULL;

        if (err == ESP_OK &&
            esp_ota_end(ota_handle) == ESP_OK &&
            esp_ota_set_boot_partition(ota_partition) == ESP_OK) {
            Serial.printf("[OTA] 固件写入成功: %u bytes, 分区: %s\n", ota_buf_len, ota_partition->label);
            request->send(200, "text/plain", "OK");
            delay(1000);
            ESP.restart();
        } else {
            Serial.printf("[OTA] OTA 完成失败 (err=%d)\n", err);
            request->send(500, "text/plain", "写入失败");
        }
    }
}

// =====================================================
// LittleFS 文件上传（网页 OTA）— 内存缓冲模式
// =====================================================
static uint8_t *fs_upload_buf = NULL;
static size_t fs_upload_len = 0;
static size_t fs_upload_cap = 0;
static String fs_upload_name;

static void handle_fs_upload(AsyncWebServerRequest *request, String filename, size_t index,
                              uint8_t *data, size_t len, bool final) {
    if (!index) {
        // 新上传开始 — 提取纯文件名
        int lastSlash = max((int)filename.lastIndexOf('/'), (int)filename.lastIndexOf('\\'));
        fs_upload_name = (lastSlash >= 0) ? filename.substring(lastSlash + 1) : filename;
        fs_upload_len = 0;
        // 分配缓冲区（最大 128KB，index.html 约 77KB）
        if (fs_upload_buf) free(fs_upload_buf);
        fs_upload_cap = 131072;  // 128KB 缓冲区，支持更大的 index.html
        fs_upload_buf = (uint8_t *)malloc(fs_upload_cap);
        if (!fs_upload_buf) {
            Serial.printf("[FS-OTA] 内存分配失败\n");
            request->send(500, "text/plain", "内存不足");
            return;
        }
        Serial.printf("[FS-OTA] 开始接收: %s\n", fs_upload_name.c_str());
    }

    // 追加到内存缓冲区
    if (fs_upload_buf && (fs_upload_len + len <= fs_upload_cap)) {
        memcpy(fs_upload_buf + fs_upload_len, data, len);
        fs_upload_len += len;
    }

    if (final) {
        // 一次性写入 LittleFS
        String path = "/" + fs_upload_name;
        Serial.printf("[FS-OTA] 接收完成: %u bytes，写入 LittleFS...\n", fs_upload_len);
        if (LittleFS.exists(path)) LittleFS.remove(path);
        File file = LittleFS.open(path, "w");
        if (file) {
            file.write(fs_upload_buf, fs_upload_len);
            file.close();
            Serial.printf("[FS-OTA] 写入成功: %s (%u bytes)\n", path.c_str(), fs_upload_len);
            free(fs_upload_buf); fs_upload_buf = NULL;
            request->send(200, "text/plain", "OK");
            delay(500);
            ESP.restart();
        } else {
            Serial.printf("[FS-OTA] 打开文件失败: %s\n", path.c_str());
            free(fs_upload_buf); fs_upload_buf = NULL;
            request->send(500, "text/plain", "写入失败");
        }
    }
}

// =====================================================
// 公共接口实现

bool network_init(void) {
    // 检查是否有保存的 WiFi 配置
    if (strlen(g_config.ssid) == 0) {
        Serial.printf("[%s] 无 WiFi 配置，进入 AP 模式\n", TAG);
        enter_ap_mode();
        return false;
    }

    // 尝试连接 WiFi
    if (wifi_connect(g_config.ssid, g_config.password, STA_CONNECT_TIMEOUT_MS)) {
        Serial.printf("[%s] WiFi 连接成功: %s\n", TAG, WiFi.localIP().toString().c_str());

        // 尝试 NTP 同步
        time_sync_ntp();

        // 标记首次连接，显示"配置完成"页面
        g_setup_complete = false;

        return true;
    } else {
        Serial.printf("[%s] WiFi 连接超时，进入 AP 模式\n", TAG);
        enter_ap_mode();
        return false;
    }
}

// =====================================================
// 波形采集 API — GET /api/waveform?axis=0&ms=500
// 返回二进制: [sampleCount:u32][sampleRate:u32][samples:float32...]
// =====================================================
static void handle_get_waveform(AsyncWebServerRequest *request) {
    // 如果正在周期采样，拒绝
    if (g_sampling_active) {
        request->send(503, "text/plain", "采样进行中，请稍后");
        return;
    }

    int axis = 0;   // 0=X, 1=Y, 2=Z
    int ms = 500;   // 默认 500ms
    if (request->hasParam("axis")) axis = atoi(request->getParam("axis")->value().c_str());
    if (request->hasParam("ms"))   ms = atoi(request->getParam("ms")->value().c_str());
    if (axis < 0 || axis > 2) axis = 0;
    if (ms < 100) ms = 100;
    if (ms > 2000) ms = 2000;

    // ODR → Hz 映射（与 main.ino 一致）
    uint32_t sample_rate = 800;
    switch (g_config.accel_odr) {
        case 0x05: sample_rate = 1600; break;
        case 0x06: sample_rate = 800;  break;
        case 0x07: sample_rate = 400;  break;
        case 0x08: sample_rate = 200;  break;
        case 0x09: sample_rate = 100;  break;
        case 0x0A: sample_rate = 50;   break;
        case 0x0B: sample_rate = 25;   break;
        case 0x0C: sample_rate = 12;   break;
    }
    uint32_t num_samples = (uint32_t)sample_rate * ms / 1000;
    if (num_samples > 8000) num_samples = 8000;  // 安全上限

    // 分配缓冲区: 8 bytes header + N*4 bytes float32
    size_t buf_size = 8 + num_samples * 4;
    uint8_t *buf = (uint8_t *)malloc(buf_size);
    if (!buf) {
        request->send(500, "text/plain", "内存不足");
        return;
    }

    Serial.printf("[WAVEFORM] axis=%d ms=%d rate=%lu n=%lu\n", axis, ms, sample_rate, num_samples);

    // 唤醒传感器，配置为连续采样
    sensor_wakeup();
    delay(10);

    // 清空 FIFO
    sensor_write_reg(ICM42607_REG_FIFO_CONFIG1, FIFO_CONFIG1_STREAM | FIFO_CONFIG1_BYPASS);
    delayMicroseconds(100);
    sensor_write_reg(ICM42607_REG_FIFO_CONFIG1, FIFO_CONFIG1_STREAM | FIFO_CONFIG1_NORMAL);
    delay(1);

    // 采集原始数据
    float sens = sensor_get_accel_sensitivity(g_config.accel_fs);
    uint32_t collected = 0;
    float *samples = (float *)(buf + 8);
    unsigned long start_ms = millis();
    unsigned long timeout_ms = ms * 3;

    while (collected < num_samples && (millis() - start_ms) < timeout_ms) {
        uint16_t fifo_count = sensor_fifo_level();
        if (fifo_count < 1) {
            delayMicroseconds(500);
            continue;
        }

        // 读一批
        int16_t raw[128 * 3];  // 最多 128 个样本
        uint16_t to_read = (fifo_count > 128) ? 128 : fifo_count;
        uint16_t read_n = sensor_fifo_burst_read(raw, to_read);

        for (uint16_t i = 0; i < read_n && collected < num_samples; i++) {
            samples[collected++] = raw[i * 3 + axis] / sens;
        }
    }

    // 传感器回到低功耗
    sensor_enter_low_power();

    // 填写 header
    memcpy(buf, &collected, 4);
    memcpy(buf + 4, &sample_rate, 4);

    Serial.printf("[WAVEFORM] 采集完成: %lu samples\n", collected);

    // 发送二进制响应
    AsyncWebServerResponse *response = request->beginResponse_P(200, "application/octet-stream", buf, buf_size);
    request->send(response);
    free(buf);
}

// =====================================================
// 基线倍数下发
// =====================================================
static void handle_baseline_multiplier(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) {
    if (index + len != total) return;  // 等待完整 body
    JsonDocument doc;
    if (deserializeJson(doc, data, len)) {
        request->send(400, "application/json", "{\"error\":\"JSON parse error\"}");
        return;
    }
    float vm = doc["vel_multiplier"] | 0.0f;
    float km = doc["kurt_multiplier"] | 0.0f;
    baseline_set_multipliers(vm, km);
    request->send(200, "application/json", "{\"status\":\"ok\"}");
}

void web_server_start(void) {
    // 全局 CORS 头：允许跨域访问（多设备扫描/手动添加必需）
    DefaultHeaders::Instance().addHeader("Access-Control-Allow-Origin", "*");
    DefaultHeaders::Instance().addHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    DefaultHeaders::Instance().addHeader("Access-Control-Allow-Headers", "Content-Type");

    // 创建服务器实例
    server = new AsyncWebServer(80);
    ws = new AsyncWebSocket("/ws");

    // WebSocket 配置
    ws->onEvent(on_ws_event);
    server->addHandler(ws);

    // 全局 OPTIONS 预检请求处理（CORS 跨域必需）
    server->on("*", HTTP_OPTIONS, [](AsyncWebServerRequest *request) {
        request->send(204);
    });

    // API 路由
    server->on("/api/realtime", HTTP_GET, handle_get_realtime);
    server->on("/api/history", HTTP_GET, handle_get_history);
    server->on("/api/config", HTTP_POST, handle_post_config, NULL, handle_config_body);
    server->on("/api/status", HTTP_GET, handle_get_status);
    server->on("/ota", HTTP_GET, handle_get_ota);
    server->on("/api/ota", HTTP_POST,
        [](AsyncWebServerRequest *request) {},
        handle_ota_upload);
    server->on("/api/fs-upload", HTTP_POST,
        [](AsyncWebServerRequest *request) {},
        handle_fs_upload);
    server->on("/api/scan", HTTP_GET, handle_get_scan);
    server->on("/api/waveform", HTTP_GET, handle_get_waveform);

    // 基线管理 API
    server->on("/api/baseline", HTTP_GET, [](AsyncWebServerRequest *request) {
        const BaselineData *bl = baseline_get_data();
        JsonDocument doc;
        doc["valid"] = bl->valid;
        doc["enabled"] = bl->enabled;
        doc["samples"] = bl->samples;
        doc["bl_velocity"] = bl->bl_velocity;
        doc["bl_kurtosis"] = bl->bl_kurtosis;
        doc["vel_multiplier"] = bl->vel_multiplier;
        doc["kurt_multiplier"] = bl->kurt_multiplier;
        doc["adaptive_vel_threshold"] = baseline_get_velocity_threshold();
        doc["adaptive_kurt_threshold"] = baseline_get_kurtosis_threshold();
        doc["fixed_vel_threshold"] = g_config.velocity_threshold;
        doc["fixed_kurt_threshold"] = g_config.kurtosis_threshold;
        String resp;
        serializeJson(doc, resp);
        request->send(200, "application/json", resp);
    });

    server->on("/api/baseline/reset", HTTP_POST, [](AsyncWebServerRequest *request) {
        baseline_reset();
        request->send(200, "application/json", "{\"status\":\"ok\"}");
    });

    server->on("/api/baseline/enable", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (request->hasParam("value", true)) {
            String val = request->getParam("value", true)->value();
            baseline_set_enabled(val == "1" || val == "true");
        } else {
            // toggle
            baseline_set_enabled(!baseline_is_enabled());
        }
        request->send(200, "application/json",
            baseline_is_enabled() ? "{\"enabled\":true}" : "{\"enabled\":false}");
    });

    server->on("/api/baseline/multiplier", HTTP_POST,
        [](AsyncWebServerRequest *request) {},
        NULL,
        handle_baseline_multiplier);

    // 温度校准 API
    server->on("/api/calib", HTTP_GET, [](AsyncWebServerRequest *request) {
        const TempCalibData *cd = temp_calib_get_data();
        TempCalibState state = temp_calib_get_state();
        uint16_t valid_frames, total_frames;
        uint8_t retry_count;
        temp_calib_get_progress(&valid_frames, &total_frames, &retry_count);

        JsonDocument doc;
        // 状态信息
        switch (state) {
            case TEMP_CALIB_IDLE:    doc["state"] = "idle"; break;
            case TEMP_CALIB_RUNNING: doc["state"] = "running"; break;
            case TEMP_CALIB_DONE:    doc["state"] = "done"; break;
            case TEMP_CALIB_FAILED:  doc["state"] = "failed"; break;
        }
        doc["valid"] = cd->valid;
        doc["progress_frames"] = valid_frames;
        doc["target_frames"] = total_frames;
        doc["retry_count"] = retry_count;

        // 校准系数
        doc["bias_base_x"] = cd->bias_base_x;
        doc["bias_base_y"] = cd->bias_base_y;
        doc["bias_base_z"] = cd->bias_base_z;
        doc["k1_x"] = cd->k1_x;
        doc["k1_y"] = cd->k1_y;
        doc["k1_z"] = cd->k1_z;
        doc["k2_x"] = cd->k2_x;
        doc["k2_y"] = cd->k2_y;
        doc["k2_z"] = cd->k2_z;
        doc["T_ref"] = cd->T_ref;
        doc["learn_count"] = cd->learn_count;

        // 当前温度下的补偿值
        float last_temp = baseline_get_last_temperature();
        if (cd->valid && last_temp != 0.0f) {
            doc["current_bias_x"] = temp_calib_get_x_bias(last_temp);
            doc["current_bias_y"] = temp_calib_get_y_bias(last_temp);
            doc["current_bias_z"] = temp_calib_get_z_bias(last_temp);
            doc["current_temp"] = last_temp;
        }

        String resp;
        serializeJson(doc, resp);
        request->send(200, "application/json", resp);
    });

    server->on("/api/calib/reset", HTTP_POST, [](AsyncWebServerRequest *request) {
        temp_calib_reset();
        // 自动触发重新校准
        temp_calib_start();
        request->send(200, "application/json", "{\"status\":\"ok\",\"action\":\"recalibrating\"}");
    });

    server->on("/api/wifi", HTTP_GET, [](AsyncWebServerRequest *request) {
        Serial.printf("[%s] GET /api/wifi called\n", TAG);
        if (!request->hasParam("ssid")) {
            request->send(400, "text/plain", "Missing ssid parameter");
            return;
        }
        String ssid = request->getParam("ssid")->value();
        String password = request->hasParam("password") ? request->getParam("password")->value() : "";
        Serial.printf("[%s] WiFi config: SSID=[%s] PASS=[%s]\n", TAG, ssid.c_str(), password.c_str());

        strlcpy(g_config.ssid, ssid.c_str(), sizeof(g_config.ssid));
        strlcpy(g_config.password, password.c_str(), sizeof(g_config.password));
        config_save();
        Serial.printf("[%s] WiFi config saved to NVS\n", TAG);

        request->send(200, "text/html", "<h3>配置已保存，设备重启中...</h3><p>等待约30秒后检查 VIBE_SENSOR_AP 是否消失</p>");
        delay(500);
        ESP.restart();
    });

    // 配网页面（AP 模式）
    server->on("/config", HTTP_GET, [](AsyncWebServerRequest *request) {
        // 动态生成 AP 名称（MAC 后 4 位）
        uint8_t mac[6];
        WiFi.macAddress(mac);
        char ap_ssid[32];
        snprintf(ap_ssid, sizeof(ap_ssid), "sensor-%02X%02X", mac[4], mac[5]);

        String html = R"(
<!DOCTYPE html>
<html>
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>)" + String(ap_ssid) + R"(</title>
    <style>
        body { font-family: Arial, sans-serif; max-width: 400px; margin: 40px auto; padding: 20px; background: #f5f5f5; }
        h1 { color: #333; font-size: 20px; }
        .step { background: #e8f4f8; border-left: 4px solid #2196F3; padding: 12px; margin: 10px 0; border-radius: 4px; font-size: 14px; }
        .tip { background: #fff3cd; border-left: 4px solid #ffc107; padding: 12px; margin: 10px 0; border-radius: 4px; font-size: 14px; }
        .ok { background: #d4edda; border-left: 4px solid #28a745; padding: 12px; margin: 10px 0; border-radius: 4px; font-size: 14px; }
        .err { background: #f8d7da; border-left: 4px solid #dc3545; padding: 12px; margin: 10px 0; border-radius: 4px; font-size: 14px; }
        label { display: block; margin-top: 10px; font-weight: bold; font-size: 14px; }
        input { width: 100%; padding: 10px; margin: 5px 0 10px; box-sizing: border-box; border: 1px solid #ccc; border-radius: 4px; font-size: 16px; }
        button { width: 100%; padding: 12px; background: #007bff; color: white; border: none; border-radius: 4px; cursor: pointer; font-size: 16px; margin-top: 5px; }
        button:hover { background: #0056b3; }
        button:disabled { background: #999; cursor: not-allowed; }
        #status { margin-top: 15px; padding: 12px; border-radius: 4px; display: none; font-size: 14px; }
    </style>
</head>
<body>
    <h1>振动传感器配网</h1>
    <div class="tip"><b>重要：</b>请确保手机已关闭移动数据，仅通过本热点 <b>)" + String(ap_ssid) + R"(</b> 联网</div>
    <form id="wifiForm">
        <label>WiFi 名称 (2.4GHz):</label>
        <input type="text" id="ssid" placeholder="输入 2.4G WiFi 名称" required>
        <label>WiFi 密码:</label>
        <input type="password" id="password" placeholder="输入 WiFi 密码">
        <button type="submit" id="btn">保存并连接</button>
    </form>
    <div id="status"></div>
    <div id="result" style="display:none;">
        <div class="step"><b>提交后请按以下步骤判断结果：</b><br>
        1. 等待约 30 秒<br>
        2. 如果 <b>热点消失</b> → <span style="color:green;">连接成功</span>，传感器已加入你家 WiFi<br>
        3. 如果 <b>热点重新出现</b> → <span style="color:red;">连接失败</span>，检查密码或 WiFi 是否为 2.4GHz<br>
        4. 连接成功后，在浏览器访问 <b>http://传感器IP</b> 即可看到配置完成页面<br>
        5. IP 地址可在路由器管理页面（通常 192.168.1.1）的"已连接设备"中找到</div>
    </div>
    <script>
        const btn = document.getElementById('btn');
        const statusDiv = document.getElementById('status');
        const resultDiv = document.getElementById('result');
        const apName = ')" + String(ap_ssid) + R"(';
        document.getElementById('wifiForm').onsubmit = async (e) => {
            e.preventDefault();
            const ssid = document.getElementById('ssid').value;
            const password = document.getElementById('password').value;
            btn.disabled = true;
            btn.textContent = '正在保存...';
            statusDiv.className = 'info';
            statusDiv.textContent = '正在发送配置...';
            statusDiv.style.display = 'block';
            // GET 方式提交（ESPAsyncWebServer 最可靠的通信方式）
            const url = '/api/wifi?ssid=' + encodeURIComponent(ssid) + '&password=' + encodeURIComponent(password);
            try {
                const res = await fetch(url);
                if (res.ok) {
                    statusDiv.className = 'ok';
                    statusDiv.textContent = '配置已保存！设备正在重启连接 WiFi...';
                    statusDiv.style.display = 'block';
                }
            } catch (err) {
                // 设备重启后连接断开，fetch会失败，这是正常现象
            }
            btn.textContent = '已发送';
            resultDiv.style.display = 'block';
        };
    </script>
</body>
</html>
        )";
        request->send(200, "text/html", html);
    });

    // Captive Portal：拦截各平台的网络检测请求，直接返回配网页面
    // Apple: /hotspot-detect.html → 200 "Success"
    // Android: /generate_204 → 204 No Content
    // Windows: /connecttest.txt, /ncsi.txt
    server->on("/hotspot-detect.html", HTTP_GET, [](AsyncWebServerRequest *request) {
        request->send(200, "text/html", "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>");
    });
    server->on("/generate_204", HTTP_GET, [](AsyncWebServerRequest *request) {
        request->send(204);
    });
    server->on("/gen_204", HTTP_GET, [](AsyncWebServerRequest *request) {
        request->send(204);
    });
    server->on("/connecttest.txt", HTTP_GET, [](AsyncWebServerRequest *request) {
        request->send(200, "text/plain", "Microsoft Connect Test");
    });
    server->on("/ncsi.txt", HTTP_GET, [](AsyncWebServerRequest *request) {
        request->send(200, "text/plain", "Microsoft NCSI");
    });
    server->on("/redirect", HTTP_GET, [](AsyncWebServerRequest *request) {
        request->redirect("http://192.168.4.1/config");
    });
    server->on("/canonical.html", HTTP_GET, [](AsyncWebServerRequest *request) {
        request->send(200, "text/html", "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>");
    });
    server->on("/success.txt", HTTP_GET, [](AsyncWebServerRequest *request) {
        request->send(200, "text/plain", "success");
    });

    // 注意：onNotFound 只在所有已注册路由都不匹配时才调用
    server->onNotFound([](AsyncWebServerRequest *request) {
        String url = request->url();
        Serial.printf("[%s] NotFound: %s\n", TAG, url.c_str());
        // 尝试从 LittleFS 提供文件
        if (url.indexOf(".") > 0 && LittleFS.exists(url)) {
            request->send(LittleFS, url);
        } else if (LittleFS.exists("/index.html")) {
            request->send(LittleFS, "/index.html", "text/html");
        } else {
            request->redirect("/config");
        }
    });

    // 根路径明确处理
    server->on("/", HTTP_GET, [](AsyncWebServerRequest *request) {
        // 首次连接 WiFi 后，显示"配置完成"页面
        if (!g_setup_complete) {
            g_setup_complete = true;  // 只显示一次，之后恢复正常
            String ip = WiFi.localIP().toString();
            uint8_t mac[6];
            WiFi.macAddress(mac);
            char apName[32];
            snprintf(apName, sizeof(apName), "sensor-%02X%02X", mac[4], mac[5]);

            String html = R"(
<!DOCTYPE html>
<html>
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>配置完成</title>
    <style>
        body { font-family: Arial, sans-serif; max-width: 500px; margin: 60px auto; padding: 20px; background: #f5f5f5; text-align: center; }
        .card { background: white; border-radius: 12px; padding: 30px; box-shadow: 0 2px 10px rgba(0,0,0,0.1); }
        .success { color: #28a745; font-size: 24px; margin-bottom: 20px; }
        .ip-box { background: #e8f5e9; border: 2px solid #28a745; border-radius: 8px; padding: 15px; margin: 20px 0; font-size: 18px; }
        .ip { font-weight: bold; color: #155724; font-size: 24px; }
        .link { display: inline-block; margin-top: 20px; padding: 12px 24px; background: #28a745; color: white; text-decoration: none; border-radius: 8px; font-size: 16px; }
        .link:hover { background: #218838; }
        .tip { margin-top: 20px; font-size: 13px; color: #666; }
    </style>
</head>
<body>
    <div class="card">
        <div class="success">✅ 配网成功！</div>
        <p>传感器已连接到你的 WiFi 网络</p>
        <div class="ip-box">
            <div>IP 地址</div>
            <div class="ip">)" + ip + R"(</div>
        </div>
        <a href="http://)" + ip + R"(" class="link">访问传感器控制面板</a>
        <div class="tip">
            <p>设备名称：<b>)" + String(apName) + R"(</b></p>
            <p>请收藏此地址，以后可通过此 IP 访问传感器</p>
        </div>
    </div>
</body>
</html>
            )";
            request->send(200, "text/html", html);
            return;
        }

        // 正常页面
        if (LittleFS.exists("/index.html")) {
            request->send(LittleFS, "/index.html", "text/html");
        } else {
            request->redirect("/config");
        }
    });

    // 启动服务器
    server->begin();
    Serial.printf("[%s] Web 服务器已启动\n", TAG);

    // 启动 mDNS
    mdns_start();
}

void web_server_stop(void) {
    if (server) {
        server->end();
        delete server;
        server = NULL;
    }
    if (ws) {
        delete ws;
        ws = NULL;
    }
    mdns_stop();
}

void mdns_start(void) {
    // 动态生成 mDNS 名称：sensor-XXYY（MAC 地址后 4 位，确保唯一）
    char mdns_name[32];
    uint8_t mac[6];
    WiFi.macAddress(mac);
    snprintf(mdns_name, sizeof(mdns_name), "sensor-%02X%02X", mac[4], mac[5]);

    if (!MDNS.begin(mdns_name)) {
        Serial.printf("[%s] mDNS 启动失败\n", TAG);
        return;
    }

    // 添加服务
    MDNS.addService(MDNS_SERVICE_NAME, MDNS_SERVICE_PROTO, MDNS_SERVICE_PORT);
    Serial.printf("[%s] mDNS 服务已启动: %s.local\n", TAG, mdns_name);
}

void mdns_stop(void) {
    MDNS.end();
}

void enter_ap_mode(void) {
    WiFi.mode(WIFI_AP);
    // 动态生成 AP 名称：sensor-XXYY（MAC 地址后 4 位，确保唯一）
    char ap_ssid[32];
    uint8_t mac[6];
    WiFi.macAddress(mac);
    snprintf(ap_ssid, sizeof(ap_ssid), "sensor-%02X%02X", mac[4], mac[5]);
    WiFi.softAP(ap_ssid, AP_PASSWORD);

    // 配置 AP IP
    IPAddress ap_ip(192, 168, 4, 1);
    IPAddress gateway(192, 168, 4, 1);
    IPAddress subnet(255, 255, 255, 0);
    WiFi.softAPConfig(ap_ip, gateway, subnet);

    Serial.printf("[%s] AP 模式已启动: %s, IP: %s\n",
                  TAG, ap_ssid, WiFi.softAPIP().toString().c_str());
}

bool wifi_connect(const char *ssid, const char *password, uint32_t timeout_ms) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid, password);

    uint32_t start_time = millis();
    while (WiFi.status() != WL_CONNECTED) {
        if (millis() - start_time > timeout_ms) {
            return false;
        }
        delay(500);
        Serial.printf(".");
    }
    Serial.println();

    return true;
}

void wifi_disconnect(void) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
}

String wifi_get_ip(void) {
    if (WiFi.getMode() == WIFI_STA) {
        return WiFi.localIP().toString();
    } else {
        return WiFi.softAPIP().toString();
    }
}

bool wifi_is_connected(void) {
    return WiFi.status() == WL_CONNECTED;
}

void websocket_broadcast_feature(const FeatureReportPacket *packet) {
    if (ws) {
        ws->binaryAll((uint8_t *)packet, sizeof(FeatureReportPacket));
    }
}

void websocket_broadcast_temp(float temperature) {
    if (ws) {
        char temp_json[64];
        snprintf(temp_json, sizeof(temp_json),
                 "{\"type\":\"temp\",\"value\":%.1f}", temperature);
        ws->textAll(temp_json);
    }
}

void send_ack_response(uint8_t status) {
    AckResponsePacket ack;
    ack.header = MAGIC_UPLINK;
    ack.cmd = CMD_ACK;
    ack.status = status;
    ack.reserved = 0;

    if (ws) {
        ws->binaryAll((uint8_t *)&ack, sizeof(AckResponsePacket));
    }
}

void handle_control_command(const ControlCommandPacket *cmd) {
    // 验证密码
    if (cmd->admin_password != g_config.admin_password) {
        Serial.printf("[%s] 控制指令密码错误\n", TAG);
        send_ack_response(1);
        return;
    }

    // 参数范围校验
    float v = cmd->velocity_threshold;
    float k = cmd->kurtosis_threshold;
    if (isnan(v) || isnan(k) || isinf(v) || isinf(k) ||
        v < 0.01f || v > 100.0f || k < 1.0f || k > 50.0f) {
        Serial.printf("[%s] 控制指令参数越界: V=%.2f K=%.2f\n", TAG, v, k);
        send_ack_response(1);
        return;
    }

    // 更新阈值
    g_config.velocity_threshold = v;
    g_config.kurtosis_threshold = k;
    config_save();

    Serial.printf("[%s] 控制指令执行成功: 速度阈值=%.2f, 峭度阈值=%.2f\n", TAG, v, k);
    send_ack_response(0);
}

void get_network_status(char *buffer, size_t len) {
    snprintf(buffer, len,
             "WiFi模式: %s\n"
             "IP地址: %s\n"
             "信号强度: %d dBm\n"
             "时间同步: %s",
             WiFi.getMode() == WIFI_STA ? "STA" : "AP",
             wifi_get_ip().c_str(),
             WiFi.RSSI(),
             g_config.time_valid ? "有效" : "无效");
}
