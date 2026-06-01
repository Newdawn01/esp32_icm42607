/**
 * @file web_server.cpp
 * @brief Web 服务器模块实现
 * @version 2.0
 */

#include "web_server.h"
#include "sensor_driver.h"
#include "config_manager.h"
#include "storage_manager.h"
#include "time_sync.h"
#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>
#include <LittleFS.h>

static const char *TAG = "WEB";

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
    // 读取历史数据
    char *buffer = (char *)malloc(65536);  // 64KB 缓冲区
    if (!buffer) {
        request->send(500, "text/plain", "内存不足");
        return;
    }

    size_t len = storage_read_all_history(buffer, 65536);
    request->send(200, "text/csv", buffer);
    free(buffer);
}

static void handle_post_config(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) {
    // 解析 JSON 配置
    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, data, len);

    if (error) {
        request->send(400, "text/plain", "JSON 解析错误");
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

    // 保存配置
    config_save();

    request->send(200, "application/json", "{\"status\":\"ok\"}");
}

static void handle_get_status(AsyncWebServerRequest *request) {
    JsonDocument doc;

    // 设备信息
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
// 公共接口实现
// =====================================================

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

        return true;
    } else {
        Serial.printf("[%s] WiFi 连接超时，进入 AP 模式\n", TAG);
        enter_ap_mode();
        return false;
    }
}

void web_server_start(void) {
    // 创建服务器实例
    server = new AsyncWebServer(80);
    ws = new AsyncWebSocket("/ws");

    // WebSocket 配置
    ws->onEvent(on_ws_event);
    server->addHandler(ws);

    // API 路由
    server->on("/api/realtime", HTTP_GET, handle_get_realtime);
    server->on("/api/history", HTTP_GET, handle_get_history);
    server->on("/api/config", HTTP_POST, NULL, NULL, handle_post_config);
    server->on("/api/status", HTTP_GET, handle_get_status);
    server->on("/api/scan", HTTP_GET, handle_get_scan);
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
        String html = R"(
<!DOCTYPE html>
<html>
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>振动传感器配网</title>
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
    <div class="tip"><b>重要：</b>请确保手机已关闭移动数据，仅通过本热点 VIBE_SENSOR_AP 联网</div>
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
        1. 等待约 30-45 秒<br>
        2. 如果 <b>VIBE_SENSOR_AP 热点消失</b> → <span style="color:green;">连接成功</span>，传感器已加入你家 WiFi<br>
        3. 如果 <b>VIBE_SENSOR_AP 重新出现</b> → <span style="color:red;">连接失败</span>，检查密码或 WiFi 是否为 2.4GHz<br>
        4. 设备 LED 闪烁: <b>慢闪(1s)</b>=已连网, <b>快闪(200ms)</b>=AP等待配网</div>
        <div class="ok">连接成功后，在上位机软件输入传感器 IP 即可接收数据（IP 可从串口输出查看）</div>
    </div>
    <script>
        const btn = document.getElementById('btn');
        const statusDiv = document.getElementById('status');
        const resultDiv = document.getElementById('result');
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
                    statusDiv.textContent = '配置已保存！设备正在重启连接 WiFi，请等待约30秒...';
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

    // 静态文件服务 — 从 LittleFS 根目录服务 index.html
    // 文件不存在时自动降级到内联页面
    server->serveStatic("/", LittleFS, "/").setDefaultFile("index.html");

    // 根路径回退（当 LittleFS 没有 index.html 时）
    server->on("/", HTTP_GET, [](AsyncWebServerRequest *request) {
        request->redirect("/config");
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
    if (!MDNS.begin("vibe-sensor")) {
        Serial.printf("[%s] mDNS 启动失败\n", TAG);
        return;
    }

    // 添加服务
    MDNS.addService(MDNS_SERVICE_NAME, MDNS_SERVICE_PROTO, MDNS_SERVICE_PORT);
    Serial.printf("[%s] mDNS 服务已启动: %s.local\n", TAG, "vibe-sensor");
}

void mdns_stop(void) {
    MDNS.end();
}

void enter_ap_mode(void) {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASSWORD);

    // 配置 AP IP
    IPAddress local_ip(192, 168, 4, 1);
    IPAddress gateway(192, 168, 4, 1);
    IPAddress subnet(255, 255, 255, 0);
    WiFi.softAPConfig(local_ip, gateway, subnet);

    Serial.printf("[%s] AP 模式已启动: %s, IP: %s\n",
                  TAG, AP_SSID, WiFi.softAPIP().toString().c_str());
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
        send_ack_response(1);  // 失败
        return;
    }

    // 更新阈值
    g_config.velocity_threshold = cmd->velocity_threshold;
    g_config.kurtosis_threshold = cmd->kurtosis_threshold;
    config_save();

    Serial.printf("[%s] 控制指令执行成功: 速度阈值=%.2f, 峭度阈值=%.2f\n",
                  TAG, cmd->velocity_threshold, cmd->kurtosis_threshold);

    send_ack_response(0);  // 成功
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
