/**
 * @file web_server.h
 * @brief Web 服务器模块头文件
 * @version 2.0
 *
 * 功能：
 * - ESPAsyncWebServer 异步 Web 服务器
 * - WebSocket 实时通信
 * - mDNS 设备发现
 * - RESTful API 接口
 * - 配网门户
 */

#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include <Arduino.h>
#include "device_defines.h"

// mDNS 服务名称
#define MDNS_SERVICE_NAME   "_vibe_monitor"
#define MDNS_SERVICE_PROTO  "_tcp"
#define MDNS_SERVICE_PORT   80

// AP 模式配置
#define AP_SSID             "VIBE_00"     // 默认，实际使用 enter_ap_mode 中的动态名称
#define AP_PASSWORD         ""
#define AP_IP               "192.168.4.1"
#define AP_GATEWAY          "192.168.4.1"
#define AP_SUBNET           "255.255.255.0"

// STA 连接超时时间
#define STA_CONNECT_TIMEOUT_MS  30000   // 30秒

/**
 * @brief 初始化网络服务
 * @return true 成功进入 STA 模式, false 进入 AP 模式
 */
bool network_init(void);

/**
 * @brief 启动 Web 服务器
 */
void web_server_start(void);

/**
 * @brief 停止 Web 服务器
 */
void web_server_stop(void);

/**
 * @brief 启动 mDNS 服务
 */
void mdns_start(void);

/**
 * @brief 停止 mDNS 服务
 */
void mdns_stop(void);

/**
 * @brief 进入 AP 配网模式
 */
void enter_ap_mode(void);

/**
 * @brief 尝试连接 WiFi
 * @param ssid WiFi 名称
 * @param password WiFi 密码
 * @param timeout_ms 超时时间（毫秒）
 * @return true 连接成功
 */
bool wifi_connect(const char *ssid, const char *password, uint32_t timeout_ms);

/**
 * @brief 断开 WiFi 连接
 */
void wifi_disconnect(void);

/**
 * @brief 获取当前 IP 地址
 * @return IP 地址字符串
 */
String wifi_get_ip(void);

/**
 * @brief 检查 WiFi 是否已连接
 * @return true 已连接
 */
bool wifi_is_connected(void);

/**
 * @brief 通过 WebSocket 广播特征数据
 * @param packet 特征数据包
 */
void websocket_broadcast_feature(const FeatureReportPacket *packet);

/**
 * @brief 通过 WebSocket 广播温度数据（独立 JSON 消息）
 * @param temperature 温度值 (°C)
 */
void websocket_broadcast_temp(float temperature);

/**
 * @brief 发送应答包
 * @param status 状态码 (0=成功, 1=失败)
 */
void send_ack_response(uint8_t status);

/**
 * @brief 处理控制指令
 * @param cmd 控制指令包
 */
void handle_control_command(const ControlCommandPacket *cmd);

/**
 * @brief 获取网络状态
 * @param buffer 输出缓冲区
 * @param len 缓冲区长度
 */
void get_network_status(char *buffer, size_t len);

#endif // WEB_SERVER_H
