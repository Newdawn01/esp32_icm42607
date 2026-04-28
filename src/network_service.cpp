#include "network_service.h"
#include "config_manager.h"
#include <Arduino.h>
#include <WiFi.h>
#include <cstring>

static const char *TAG = "NETWORK";
WiFiUDP udp_receiver;  // 用于接收命令
WiFiUDP udp_sender;    // 用于发送数据
bool wifi_connected = false;

void initNetwork(void) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(currentConfig.ssid, currentConfig.password);
    
    int retry_count = 0;
    while (WiFi.status() != WL_CONNECTED && retry_count < 100) {
        delay(100);
        retry_count++;
    }
    
    if (WiFi.status() == WL_CONNECTED) {
        wifi_connected = true;
        Serial.printf("[%s] WiFi连接成功! IP: %s\n", TAG, WiFi.localIP().toString().c_str());
        udp_receiver.begin(8234); // 开启本地监听端口，接收上位机下发指令
        Serial.printf("[%s] UDP接收端口已绑定 8234\n", TAG);
    } else {
        Serial.printf("[%s] WiFi连接失败，进入离线模式\n", TAG);
    }
}

int sendPacket(IndustrialDataPacket *packet) {
    if (!wifi_connected || WiFi.status() != WL_CONNECTED) return -1; 
    
    // 使用独立的发送对象，避免与接收端口冲突
    udp_sender.beginPacket(currentConfig.targetIP, 8234);
    
    // 新协议：16字节头 + packet->length(数据域) + 2字节尾
    // 总发送字节数 = 16 + packet->length + 2
    size_t total_send_bytes = 16 + packet->length + 2;
    size_t sent = udp_sender.write((uint8_t *)packet, total_send_bytes);
    int result = udp_sender.endPacket();

    return (result && sent == total_send_bytes) ? sent : -1;
}

int sendFeaturePacket(FeatureDataPacket *packet) {
    if (!wifi_connected || WiFi.status() != WL_CONNECTED) return -1;

    udp_sender.beginPacket(currentConfig.targetIP, 8234);

    // FeatureDataPacket 固定 42 字节：
    // 16(头) + 24(FeaturePayload) + 2(尾) = 42
    // 不用 sizeof()，避免编译器优化导致大小不一致
    size_t total_send_bytes = 42;
    size_t sent = udp_sender.write((uint8_t *)packet, total_send_bytes);
    int result = udp_sender.endPacket();

    return (result && sent == total_send_bytes) ? sent : -1;
}

void sendAckPacket(uint8_t ack_cmd, uint8_t status) {
    if (!wifi_connected || WiFi.status() != WL_CONNECTED) return;
    
    AckPacket ack;
    ack.header = 0x5549A54D;
    ack.length = 0x0003;
    ack.cmd = 0x11;
    ack.address = currentConfig.addressCode;
    ack.ack_cmd = ack_cmd;
    ack.status = status;
    ack.tail = 0xA5A5;

    // 回发给远端（根据最新接收到的远端 IP 和端口）
    udp_receiver.beginPacket(udp_receiver.remoteIP(), udp_receiver.remotePort());
    udp_receiver.write((uint8_t *)&ack, sizeof(AckPacket));
    udp_receiver.endPacket();
    
    Serial.printf("[%s] 已发送 ACK，回应 Cmd: 0x%02X, Status: 0x%02X\n", TAG, ack_cmd, status);
}