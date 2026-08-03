/**
 * @file mqtt_client.cpp
 * @brief MQTT 客户端模块实现（PubSubClient 版）
 * @version 1.1
 * @date 2026-06-12
 *
 * 使用 PubSubClient（基于 WiFiClient，无 AsyncTCP 冲突）
 * Broker 和凭据必须通过私有构建参数提供。
 */

#include "mqtt_client.h"
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Update.h>
#include <ctype.h>
#include <mbedtls/sha256.h>
#include <esp_wifi.h>
#include <esp_timer.h>
#include <esp_system.h>
#include "auto_version.h"
#include "config_manager.h"

static const char *TAG = "MQTT";

// =====================================================
// MQTT 客户端实例（基于 WiFiClient）
// =====================================================
static WiFiClient g_wifi_client;
static PubSubClient g_mqtt_client(g_wifi_client);

// 设备 ID（MAC 地址生成）
static char g_device_id[13] = {0};

// 连接状态
static volatile bool g_mqtt_connected = false;

// Topic 缓冲区
static char g_topic_data[64];
static char g_topic_alarm[64];
static char g_topic_status[64];
static char g_topic_cmd[64];
static char g_topic_waveform[64];
static char g_topic_fft[64];

static const uint32_t MQTT_WAVEFORM_MAX_POINTS = 256;

// 重连控制
static unsigned long g_last_connect_attempt = 0;
static const unsigned long MQTT_RECONNECT_INTERVAL_MS = 5000;

// 上一次报警状态（用于检测变化）
static uint8_t g_prev_alarm = 0xFF;

static uint8_t hz_to_odr(int hz) {
    if (hz >= 1600) return ACCEL_ODR_1_6KHZ;
    if (hz >= 800) return ACCEL_ODR_800HZ;
    if (hz >= 400) return ACCEL_ODR_400HZ;
    if (hz >= 200) return ACCEL_ODR_200HZ;
    if (hz >= 100) return ACCEL_ODR_100HZ;
    if (hz >= 50) return ACCEL_ODR_50HZ;
    return ACCEL_ODR_25HZ;
}

static uint8_t g_to_accel_fs(float range_g) {
    if (range_g >= 16.0f) return ACCEL_FS_16G;
    if (range_g >= 8.0f) return ACCEL_FS_8G;
    if (range_g >= 4.0f) return ACCEL_FS_4G;
    return ACCEL_FS_2G;
}

// Implemented by the main sampling task. MQTT callbacks only enqueue requests.
extern void request_immediate_sampling(void);
extern void request_self_test(void);

// =====================================================
// 设备 ID 生成（MAC 地址 → 12 位十六进制）
// =====================================================
static void generate_device_id(void) {
    uint8_t mac[6];
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    snprintf(g_device_id, sizeof(g_device_id),
             "%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    Serial.printf("[MQTT] Device ID: %s\n", g_device_id);
}

// =====================================================
// 构建 Topic 字符串
// =====================================================
static void build_topics(void) {
    snprintf(g_topic_data, sizeof(g_topic_data),
             "%s/%s/data", MQTT_TOPIC_PREFIX, g_device_id);
    snprintf(g_topic_alarm, sizeof(g_topic_alarm),
             "%s/%s/alarm", MQTT_TOPIC_PREFIX, g_device_id);
    snprintf(g_topic_status, sizeof(g_topic_status),
             "%s/%s/status", MQTT_TOPIC_PREFIX, g_device_id);
    snprintf(g_topic_cmd, sizeof(g_topic_cmd),
             "%s/%s/cmd", MQTT_TOPIC_PREFIX, g_device_id);
    snprintf(g_topic_waveform, sizeof(g_topic_waveform),
             "%s/%s/waveform", MQTT_TOPIC_PREFIX, g_device_id);
    snprintf(g_topic_fft, sizeof(g_topic_fft),
             "%s/%s/fft", MQTT_TOPIC_PREFIX, g_device_id);
    Serial.printf("[MQTT] Topics: %s / %s / %s / %s / %s / %s\n",
                  g_topic_data, g_topic_alarm, g_topic_status, g_topic_cmd,
                  g_topic_waveform, g_topic_fft);
}

static bool sha256_matches(const unsigned char *digest, const char *expected) {
    if (!expected || strlen(expected) != 64) return false;
    for (size_t i = 0; i < 32; i++) {
        char hex[3];
        snprintf(hex, sizeof(hex), "%02x", digest[i]);
        if (hex[0] != tolower(expected[i * 2]) || hex[1] != tolower(expected[i * 2 + 1])) return false;
    }
    return true;
}

static bool perform_ota_update(const char *url, const char *expected_sha256) {
    if (!url || (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0)) {
        Serial.println("[OTA] 拒绝非 HTTP(S) 固件地址");
        return false;
    }
    if (strncmp(url, "https://", 8) == 0) {
        Serial.println("[OTA] 当前构建未配置 CA 证书，拒绝 HTTPS 地址");
        return false;
    }

    HTTPClient http;
    if (!http.begin(url)) {
        Serial.println("[OTA] HTTP 初始化失败");
        return false;
    }
    http.setTimeout(15000);
    const int status = http.GET();
    const int total = http.getSize();
    if (status != HTTP_CODE_OK || total <= 0 || total > 1536 * 1024) {
        Serial.printf("[OTA] 下载响应无效: status=%d size=%d\n", status, total);
        http.end();
        return false;
    }
    if (!Update.begin((size_t)total)) {
        Serial.printf("[OTA] OTA 分区不可用: %s\n", Update.errorString());
        http.end();
        return false;
    }

    WiFiClient *stream = http.getStreamPtr();
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts_ret(&sha, 0);
    uint8_t buffer[1024];
    size_t written = 0;
    unsigned long last_data = millis();
    bool ok = true;
    while (written < (size_t)total) {
        const int available = stream->available();
        if (available <= 0) {
            if (millis() - last_data > 15000) { ok = false; break; }
            delay(2);
            continue;
        }
        const size_t want = min((size_t)available, sizeof(buffer));
        const int received = stream->readBytes(buffer, want);
        if (received <= 0) { ok = false; break; }
        last_data = millis();
        if (Update.write(buffer, (size_t)received) != (size_t)received) { ok = false; break; }
        mbedtls_sha256_update_ret(&sha, buffer, (size_t)received);
        written += (size_t)received;
        Serial.printf("[OTA] 下载进度: %u/%u\n", (unsigned)written, (unsigned)total);
    }

    unsigned char digest[32];
    mbedtls_sha256_finish_ret(&sha, digest);
    mbedtls_sha256_free(&sha);
    if (ok && expected_sha256 && expected_sha256[0] != '\0' && !sha256_matches(digest, expected_sha256)) {
        Serial.println("[OTA] SHA-256 校验失败");
        ok = false;
    }
    if (!ok || written != (size_t)total || !Update.end(false) || !Update.isFinished()) {
        Update.abort();
        http.end();
        Serial.println("[OTA] 固件写入失败");
        return false;
    }
    http.end();
    Serial.println("[OTA] 固件校验通过，设备即将重启");
    delay(500);
    ESP.restart();
    return true;
}

static void handle_command(char *topic, byte *payload, unsigned int length) {
    if (strcmp(topic, g_topic_cmd) != 0) return;

    JsonDocument doc;
    if (deserializeJson(doc, payload, length) != DeserializationError::Ok) {
        Serial.println("[MQTT] Invalid command JSON");
        return;
    }

    const char *cmd = doc["cmd"] | "";
    if (strcmp(cmd, "reboot") == 0) {
        Serial.println("[MQTT] Reboot command received");
        delay(1000);
        ESP.restart();
    } else if (strcmp(cmd, "factory_reset") == 0) {
        Serial.println("[MQTT] Factory reset command received");
        config_reset();
        delay(1000);
        ESP.restart();
    } else if (strcmp(cmd, "acquire") == 0) {
        Serial.println("[MQTT] Acquire command received");
        request_immediate_sampling();
    } else if (strcmp(cmd, "self_test") == 0) {
        Serial.println("[MQTT] Self-test command received");
        request_self_test();
    } else if (strcmp(cmd, "ota_update") == 0) {
        const char *url = doc["url"] | "";
        const char *sha256 = doc["sha256"] | "";
        Serial.printf("[OTA] 收到远程升级命令: version=%s\n", doc["version"] | "unknown");
        if (!perform_ota_update(url, sha256)) {
            Serial.println("[OTA] 远程升级失败，继续运行当前固件");
        }
    } else if (strcmp(cmd, "update_config") == 0) {
        const char *key = doc["key"] | "";
        JsonVariant value = doc["value"];
        bool changed = false;
        if (strcmp(key, "lowpower.heartbeat_sec") == 0 || strcmp(key, "sample_interval_sec") == 0) {
            g_config.sample_interval_sec = constrain(value.as<int>(), 10, 86400);
            changed = true;
        } else if (strcmp(key, "acquisition.odr_hz") == 0) {
            g_config.accel_odr = hz_to_odr(value.as<int>());
            changed = true;
        } else if (strcmp(key, "acquisition.range_g") == 0) {
            g_config.accel_fs = g_to_accel_fs(value.as<float>());
            changed = true;
        } else if (strcmp(key, "acquisition.acquire_ms") == 0) {
            g_config.sample_duration_sec = constrain((value.as<int>() + 999) / 1000, 1, 30);
            changed = true;
        } else if (strcmp(key, "thresholds.rmsWarning") == 0 || strcmp(key, "velocity_threshold") == 0) {
            g_config.velocity_threshold = value.as<float>();
            changed = true;
        } else if (strcmp(key, "thresholds.kurtosisWarning") == 0 || strcmp(key, "kurtosis_threshold") == 0) {
            g_config.kurtosis_threshold = value.as<float>();
            changed = true;
        }
        if (changed) {
            config_save();
            Serial.printf("[MQTT] Config updated: %s\n", key);
        } else {
            Serial.printf("[MQTT] Unsupported config key: %s\n", key);
        }
    } else {
        Serial.printf("[MQTT] Unsupported command: %s\n", cmd);
    }
}

// =====================================================
// 公共 API 实现
// =====================================================

void mqtt_client_init(void) {
    Serial.println("[MQTT] Initializing...");

    generate_device_id();
    build_topics();

    g_mqtt_client.setServer(MQTT_BROKER_HOST, MQTT_BROKER_PORT);
    g_mqtt_client.setCallback(handle_command);
    g_mqtt_client.setBufferSize(2048);  // waveform packet: 12-byte header + 256 floats

    Serial.printf("[MQTT] Configured: %s:%d\n", MQTT_BROKER_HOST, MQTT_BROKER_PORT);
}

void mqtt_connect(void) {
    if (strlen(MQTT_BROKER_HOST) == 0) {
        static bool warned = false;
        if (!warned) {
            Serial.println("[MQTT] 未配置 Broker，跳过连接");
            warned = true;
        }
        return;
    }
    // 需要重连 或 首次连接
    if (g_mqtt_client.connected()) {
        // 保持连接（PubSubClient 需要定期调用 loop）
        g_mqtt_client.loop();
        return;
    }

    if (millis() - g_last_connect_attempt < MQTT_RECONNECT_INTERVAL_MS) {
        return;  // 还没到重试时间
    }
    g_last_connect_attempt = millis();

    Serial.printf("[MQTT] Connecting to %s:%d...\n", MQTT_BROKER_HOST, MQTT_BROKER_PORT);

    // 用设备 ID 作为 MQTT Client ID
    bool connected = false;
    const bool has_username = strlen(MQTT_USERNAME) > 0;
    const bool has_password = strlen(MQTT_PASSWORD) > 0;
    if (has_username && has_password) {
        connected = g_mqtt_client.connect(g_device_id, MQTT_USERNAME, MQTT_PASSWORD);
    } else if (!has_username && !has_password) {
        // Preserve the original anonymous EMQX development-broker flow.
        connected = g_mqtt_client.connect(g_device_id);
    } else {
        Serial.println("[MQTT] 凭据不完整，跳过连接");
    }

    if (connected) {
        g_mqtt_connected = true;
        g_mqtt_client.subscribe(g_topic_cmd);
        Serial.printf("[MQTT] Connected! Client ID: %s\n", g_device_id);

        // 发布遗嘱消息（LWT）— PubSubClient 不直接支持 LWT
        // 但我们可以在连接后立即发布一条 online 消息
    } else {
        g_mqtt_connected = false;
        Serial.printf("[MQTT] Connect failed, rc=%d\n", g_mqtt_client.state());
    }
}

void mqtt_publish_data(uint8_t addr,
                       float vx, float vy, float vz,
                       float kx, float ky, float kz,
                       float axp, float ayp, float azp,
                       float dpx, float dpy, float dpz,
                       uint8_t alarm, float temp, uint8_t battery) {
    if (!g_mqtt_client.connected()) return;

    JsonDocument doc;
    doc["addr"] = addr;
    doc["ts"] = (uint32_t)(esp_timer_get_time() / 1000000ULL);

    doc["vx"] = roundf(vx * 100.0f) / 100.0f;
    doc["vy"] = roundf(vy * 100.0f) / 100.0f;
    doc["vz"] = roundf(vz * 100.0f) / 100.0f;

    doc["kx"] = roundf(kx * 100.0f) / 100.0f;
    doc["ky"] = roundf(ky * 100.0f) / 100.0f;
    doc["kz"] = roundf(kz * 100.0f) / 100.0f;

    doc["axp"] = roundf(axp * 1000.0f) / 1000.0f;
    doc["ayp"] = roundf(ayp * 1000.0f) / 1000.0f;
    doc["azp"] = roundf(azp * 1000.0f) / 1000.0f;

    doc["dpx"] = roundf(dpx * 10.0f) / 10.0f;
    doc["dpy"] = roundf(dpy * 10.0f) / 10.0f;
    doc["dpz"] = roundf(dpz * 10.0f) / 10.0f;

    doc["alarm"] = alarm;
    doc["temp"] = roundf(temp * 10.0f) / 10.0f;
    doc["battery"] = battery;

    char payload[512];
    size_t len = serializeJson(doc, payload, sizeof(payload));

    g_mqtt_client.publish(g_topic_data, payload, len);
}

static void mqtt_publish_waveform_axis(uint8_t axis, const float *samples,
                                       size_t sample_count, float sample_rate) {
    if (!g_mqtt_client.connected() || !samples || sample_count == 0) return;

    const size_t stride = (sample_count + MQTT_WAVEFORM_MAX_POINTS - 1) /
                          MQTT_WAVEFORM_MAX_POINTS;
    const uint32_t point_count = (uint32_t)((sample_count + stride - 1) / stride);
    const size_t payload_len = 12 + (size_t)point_count * sizeof(float);
    uint8_t *payload = (uint8_t *)malloc(payload_len);
    if (!payload) {
        Serial.printf("[MQTT] Waveform allocation failed axis=%u\n", axis);
        return;
    }

    // Binary format matches cloud/backend/src/services/binaryDecoder.js.
    uint16_t magic = 0x5A5B;
    memcpy(payload, &magic, sizeof(magic));
    payload[2] = axis;
    payload[3] = 0;
    memcpy(payload + 4, &point_count, sizeof(point_count));
    memcpy(payload + 8, &sample_rate, sizeof(sample_rate));
    for (uint32_t i = 0; i < point_count; i++) {
        const size_t source_index = min((size_t)i * stride, sample_count - 1);
        memcpy(payload + 12 + (size_t)i * sizeof(float),
               &samples[source_index], sizeof(float));
    }

    const bool published = g_mqtt_client.publish(
        g_topic_waveform, payload, (unsigned int)payload_len);
    Serial.printf("[MQTT] Waveform axis=%u points=%lu %s\n",
                  axis, (unsigned long)point_count,
                  published ? "published" : "publish failed");
    free(payload);
}

void mqtt_publish_waveform(const float *x, const float *y, const float *z,
                           size_t sample_count, float sample_rate) {
    if (!g_mqtt_client.connected()) return;
    mqtt_publish_waveform_axis(0, x, sample_count, sample_rate);
    mqtt_publish_waveform_axis(1, y, sample_count, sample_rate);
    mqtt_publish_waveform_axis(2, z, sample_count, sample_rate);
}

void mqtt_publish_fft(uint8_t axis, const float *freqs, const float *amps,
                      size_t count) {
    if (!g_mqtt_client.connected() || !freqs || !amps) return;

    const size_t payload_len = 8 + count * 8;
    uint8_t *payload = (uint8_t *)malloc(payload_len);
    if (!payload) {
        Serial.printf("[MQTT] FFT allocation failed axis=%u\n", axis);
        return;
    }

    uint16_t magic = 0x5A5C;
    uint32_t peak_count = (uint32_t)count;
    memcpy(payload, &magic, sizeof(magic));
    payload[2] = axis;
    payload[3] = 0;
    memcpy(payload + 4, &peak_count, sizeof(peak_count));
    for (size_t i = 0; i < count; i++) {
        memcpy(payload + 8 + i * 8, &freqs[i], sizeof(float));
        memcpy(payload + 12 + i * 8, &amps[i], sizeof(float));
    }

    const bool published = g_mqtt_client.publish(
        g_topic_fft, payload, (unsigned int)payload_len);
    Serial.printf("[MQTT] FFT axis=%u peaks=%lu %s\n",
                  axis, (unsigned long)count,
                  published ? "published" : "publish failed");
    free(payload);
}

void mqtt_publish_alarm(uint8_t addr, uint8_t alarm, float vx, float temp) {
    if (!g_mqtt_client.connected()) return;

    if (alarm == g_prev_alarm) return;
    g_prev_alarm = alarm;

    JsonDocument doc;
    doc["addr"] = addr;
    doc["ts"] = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    doc["alarm"] = alarm;
    doc["vx"] = roundf(vx * 100.0f) / 100.0f;
    doc["temp"] = roundf(temp * 10.0f) / 10.0f;

    const char *msg = "unknown";
    switch (alarm) {
        case ALARM_STATUS_NORMAL:   msg = "normal"; break;
        case ALARM_STATUS_RMS_WARN: msg = "velocity threshold exceeded"; break;
        case ALARM_STATUS_KURT_WARN: msg = "kurtosis threshold exceeded"; break;
        case ALARM_STATUS_CRITICAL: msg = "dual threshold exceeded (critical)"; break;
    }
    doc["message"] = msg;

    char payload[256];
    size_t len = serializeJson(doc, payload, sizeof(payload));

    g_mqtt_client.publish(g_topic_alarm, payload, len);
    Serial.printf("[MQTT] Alarm published: %d -> %s\n", alarm, msg);
}

void mqtt_publish_status(uint8_t addr, const char *ip, int rssi,
                         uint32_t heap, uint32_t uptime, bool sampling) {
    if (!g_mqtt_client.connected()) return;

    JsonDocument doc;
    doc["addr"] = addr;
    doc["ts"] = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    doc["ip"] = ip;
    doc["rssi"] = rssi;
    doc["heap"] = heap;
    doc["uptime"] = uptime;
    doc["fw_ver"] = FW_VERSION;
    doc["sampling"] = sampling;
    doc["online"] = true;

    char payload[256];
    size_t len = serializeJson(doc, payload, sizeof(payload));

    g_mqtt_client.publish(g_topic_status, payload, len);
}

bool mqtt_is_connected(void) {
    return g_mqtt_client.connected();
}

const char *mqtt_get_device_id(void) {
    return g_device_id;
}
