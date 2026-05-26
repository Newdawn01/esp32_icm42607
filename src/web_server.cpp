/**
 * @file web_server.cpp
 * @brief Web 服务器模块实现
 * @version 2.0
 */

#include "web_server.h"
#include "config_manager.h"
#include "storage_manager.h"
#include "time_sync.h"
#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>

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

                if (!error && doc.containsKey("epoch_time")) {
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
    // 返回当前特征值（JSON）
    JsonDocument doc;
    doc["device_addr"] = g_config.device_address;
    doc["velocity_threshold"] = g_config.velocity_threshold;
    doc["kurtosis_threshold"] = g_config.kurtosis_threshold;
    doc["time_valid"] = g_config.time_valid;
    doc["battery"] = 100;  // 假设满电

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
    if (doc.containsKey("velocity_threshold")) {
        g_config.velocity_threshold = doc["velocity_threshold"];
    }
    if (doc.containsKey("kurtosis_threshold")) {
        g_config.kurtosis_threshold = doc["kurtosis_threshold"];
    }
    if (doc.containsKey("accel_fs")) {
        g_config.accel_fs = doc["accel_fs"];
    }
    if (doc.containsKey("gyro_fs")) {
        g_config.gyro_fs = doc["gyro_fs"];
    }
    if (doc.containsKey("accel_odr")) {
        g_config.accel_odr = doc["accel_odr"];
    }
    if (doc.containsKey("gyro_odr")) {
        g_config.gyro_odr = doc["gyro_odr"];
    }
    if (doc.containsKey("sample_duration_sec")) {
        g_config.sample_duration_sec = doc["sample_duration_sec"];
    }
    if (doc.containsKey("sample_interval_min")) {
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
    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, data, len);

    if (error) {
        request->send(400, "text/plain", "JSON 解析错误");
        return;
    }

    if (!doc.containsKey("ssid") || !doc.containsKey("password")) {
        request->send(400, "text/plain", "缺少 ssid 或 password");
        return;
    }

    // 保存 WiFi 配置
    strlcpy(g_config.ssid, doc["ssid"], sizeof(g_config.ssid));
    strlcpy(g_config.password, doc["password"], sizeof(g_config.password));
    config_save();

    request->send(200, "application/json", "{\"status\":\"ok\",\"message\":\"WiFi 配置已保存，设备将重启\"}");

    // 延迟重启
    delay(1000);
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

    // 静态文件服务
    server->serveStatic("/", LittleFS, "/www/").setDefaultFile("index.html");

    // API 路由
    server->on("/api/realtime", HTTP_GET, handle_get_realtime);
    server->on("/api/history", HTTP_GET, handle_get_history);
    server->on("/api/config", HTTP_POST, NULL, NULL, handle_post_config);
    server->on("/api/status", HTTP_GET, handle_get_status);
    server->on("/api/scan", HTTP_GET, handle_get_scan);
    server->on("/api/wifi", HTTP_POST, NULL, NULL, handle_post_wifi);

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
        body { font-family: Arial; max-width: 400px; margin: 50px auto; padding: 20px; }
        h1 { color: #333; }
        input { width: 100%; padding: 10px; margin: 10px 0; box-sizing: border-box; }
        button { width: 100%; padding: 12px; background: #007bff; color: white; border: none; cursor: pointer; }
        button:hover { background: #0056b3; }
    </style>
</head>
<body>
    <h1>振动传感器配网</h1>
    <form id="wifiForm">
        <label>WiFi 名称:</label>
        <input type="text" id="ssid" required>
        <label>WiFi 密码:</label>
        <input type="password" id="password">
        <button type="submit">保存并连接</button>
    </form>
    <script>
        document.getElementById('wifiForm').onsubmit = async (e) => {
            e.preventDefault();
            const ssid = document.getElementById('ssid').value;
            const password = document.getElementById('password').value;
            const res = await fetch('/api/wifi', {
                method: 'POST',
                headers: {'Content-Type': 'application/json'},
                body: JSON.stringify({ssid, password})
            });
            const data = await res.json();
            alert(data.message);
        };
    </script>
</body>
</html>
        )";
        request->send(200, "text/html", html);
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
