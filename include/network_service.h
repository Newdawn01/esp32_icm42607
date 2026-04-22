#ifndef NETWORK_SERVICE_H
#define NETWORK_SERVICE_H

#include <stdint.h>
#include <WiFiUdp.h>
#include "device_defines.h"

extern WiFiUDP udp_receiver; // 用于接收命令
extern WiFiUDP udp_sender;   // 用于发送数据

void initNetwork(void);
int sendPacket(IndustrialDataPacket *packet);
void sendAckPacket(uint8_t ack_cmd, uint8_t status); // 新增 ACK 发送功能

#endif