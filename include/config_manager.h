#ifndef CONFIG_MANAGER_H
#define CONFIG_MANAGER_H

#include "device_defines.h"

// 暴露全局变量给其他文件使用
extern DeviceConfig currentConfig;

void initConfig(void);
void handleSerialConfig(void);
void saveConfig(void);

#endif