/**
 * @file config_manager.h
 * @brief 配置管理模块头文件
 * @version 2.0
 */

#ifndef CONFIG_MANAGER_H
#define CONFIG_MANAGER_H

#include "device_defines.h"

// 全局配置变量
extern DeviceConfig g_config;

/**
 * @brief 初始化配置管理器，从 NVS 加载配置
 */
void config_init(void);

/**
 * @brief 保存配置到 NVS
 */
void config_save(void);

/**
 * @brief 恢复出厂默认配置
 */
void config_reset(void);

/**
 * @brief 打印当前配置信息
 */
void config_print(void);

#endif // CONFIG_MANAGER_H
