/**
 * @file storage_manager.h
 * @brief 存储管理模块头文件
 * @version 2.0
 *
 * 功能：
 * - LittleFS 文件系统管理
 * - CSV 历史数据存储
 * - 7天滚动清理
 * - Web 静态文件存储
 */

#ifndef STORAGE_MANAGER_H
#define STORAGE_MANAGER_H

#include <Arduino.h>
#include "device_defines.h"

// 数据存储路径
#define DATA_DIR        "/data"
#define CSV_FILE_FORMAT "/data/%s.csv"   // YYYYMMDD.csv

// 最大存储天数
#define MAX_STORAGE_DAYS    7

/**
 * @brief 初始化存储管理器
 * @return true 成功, false 失败
 */
bool storage_init(void);

/**
 * @brief 写入一行 CSV 数据
 * @param row 数据行结构体
 * @return true 成功
 */
bool storage_write_csv_row(const CSVDataRow *row);

/**
 * @brief 读取指定日期的 CSV 数据
 * @param date 日期字符串 "YYYYMMDD"
 * @param buffer 输出缓冲区
 * @param max_len 缓冲区最大长度
 * @return 实际读取的字节数
 */
size_t storage_read_csv_by_date(const char *date, char *buffer, size_t max_len);

/**
 * @brief 读取所有历史数据（最多7天）
 * @param buffer 输出缓冲区
 * @param max_len 缓冲区最大长度
 * @return 实际读取的字节数
 */
size_t storage_read_all_history(char *buffer, size_t max_len);

/**
 * @brief 执行滚动清理（删除超过7天的文件）
 */
void storage_cleanup_old_files(void);

/**
 * @brief 获取当前日期字符串
 * @param buffer 输出缓冲区 (至少 9 字节)
 */
void storage_get_current_date(char *buffer);

/**
 * @brief 获取当前时间戳字符串
 * @param buffer 输出缓冲区 (至少 20 字节)
 */
void storage_get_timestamp(char *buffer);

/**
 * @brief 获取存储使用情况
 * @param total_kb 总空间 (KB)
 * @param used_kb 已用空间 (KB)
 */
void storage_get_usage(size_t *total_kb, size_t *used_kb);

/**
 * @brief 检查文件是否存在
 * @param path 文件路径
 * @return true 存在
 */
bool storage_file_exists(const char *path);

/**
 * @brief 列出数据目录下的所有文件
 * @param callback 回调函数
 */
void storage_list_files(void (*callback)(const char *filename));

/**
 * @brief 流式输出历史数据（避免大缓冲区）
 * @param out 输出流（AsyncResponseStream 或 Print）
 * @param max_days 最多读取最近几天的文件
 * @param hours 需要最近多少小时的数据（用于精确过滤）
 */
class Print;
void storage_stream_history(Print *out, int max_days, int hours);

#endif // STORAGE_MANAGER_H
