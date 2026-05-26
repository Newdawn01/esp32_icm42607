/**
 * @file time_sync.h
 * @brief 时间同步模块头文件
 * @version 2.0
 *
 * 功能：
 * - NTP 网络校时
 * - WebSocket 反向注入时间
 * - 时间有效性判断
 */

#ifndef TIME_SYNC_H
#define TIME_SYNC_H

#include <Arduino.h>

// NTP 服务器列表
#define NTP_SERVER_1    "ntp.aliyun.com"
#define NTP_SERVER_2    "pool.ntp.org"
#define NTP_SERVER_3    "time.windows.com"

// 时间同步超时
#define NTP_TIMEOUT_MS  5000    // 5秒

/**
 * @brief 初始化时间同步模块
 */
void time_sync_init(void);

/**
 * @brief 尝试 NTP 同步
 * @return true 同步成功
 */
bool time_sync_ntp(void);

/**
 * @brief 通过 WebSocket 反向注入时间
 * @param epoch_time Unix 时间戳（秒）
 */
void time_inject_from_websocket(uint32_t epoch_time);

/**
 * @brief 检查时间是否有效
 * @return true 时间已同步
 */
bool time_is_valid(void);

/**
 * @brief 获取当前时间戳
 * @return Unix 时间戳（秒）
 */
uint32_t time_get_epoch(void);

/**
 * @brief 获取格式化时间字符串
 * @param buffer 输出缓冲区 (至少 20 字节)
 * @param format 格式字符串 (如 "%Y-%m-%d %H:%M:%S")
 */
void time_get_formatted(char *buffer, const char *format);

/**
 * @brief 设置时区
 * @param timezone 时区字符串 (如 "CST-8")
 */
void time_set_timezone(const char *timezone);

/**
 * @brief 标记时间为无效（用于异常状态）
 */
void time_mark_invalid(void);

#endif // TIME_SYNC_H
