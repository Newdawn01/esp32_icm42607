#ifndef STORAGE_MANAGER_H
#define STORAGE_MANAGER_H

#include "device_defines.h"

void init_storage_manager(void);

int dispatch_data(IndustrialDataPacket *packet);

int dispatch_feature(FeatureDataPacket *packet);

#endif
