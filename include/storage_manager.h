#ifndef STORAGE_MANAGER_H
#define STORAGE_MANAGER_H

#include "device_defines.h"

// 初始化离线缓存模块（内部会自动处理 PSRAM 申请和任务创建）
void init_storage_manager(void);

// 统一的数据调度入口：尝试发送 -> 失败则自动入队
// 返回值：0-实时发送成功，1-入队缓存成功，-1-彻底失败（模块未初始化）
int dispatch_data(IndustrialDataPacket *packet);

#endif