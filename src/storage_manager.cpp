#include "storage_manager.h"
#include "network_service.h"
#include <Arduino.h>
#include <cstring>

static const char *TAG = "STORAGE_MGR";

static QueueHandle_t offline_queue = NULL;
static bool is_module_initialized = false;
static const int QUEUE_MAX_LEN = 1000; // 约 1MB 缓存

/**
 * 补发任务：每秒检查一次队列，有数据就尝试清空
 */
static void retransmit_task(void *pvParameters) {
    IndustrialDataPacket cached_packet;
    while (1) {
        // 降低频率，避免在断网期间过度占用 CPU
        vTaskDelay(pdMS_TO_TICKS(1000)); 

        if (offline_queue != NULL && uxQueueMessagesWaiting(offline_queue) > 0) {
            // 尝试取出最老的一包数据
            if (xQueueReceive(offline_queue, &cached_packet, 0) == pdPASS) {
                cached_packet.packet_type = PACKET_TYPE_RAW | PACKET_RETRANSMIT_FLAG;
                
                int err = sendPacket(&cached_packet);
                if (err < 0) {
                    // 依然发不出去？塞回队列头部，等下一秒再试
                    xQueueSendToFront(offline_queue, &cached_packet, 0);
                    // Serial.printf("[%s] 重传失败，网络仍不可用\n", TAG);
                }
            }
        }
    }
}

/**
 * 初始化模块：申请 PSRAM 内存并启动后台任务
 */
void init_storage_manager(void) {
    if (is_module_initialized) return;

    // 1. 在 PSRAM 中申请大块内存 (Arduino ESP32 方式)
    size_t storage_size = QUEUE_MAX_LEN * sizeof(IndustrialDataPacket);
    
    // 使用 ps_malloc 在 PSRAM 中分配内存
    uint8_t *queue_storage = NULL;
    if (psramFound()) {
        queue_storage = (uint8_t *)ps_malloc(storage_size);
    }
    
    if (queue_storage == NULL) {
        Serial.printf("[%s] PSRAM 内存申请失败！尝试使用普通内存\n", TAG);
        queue_storage = (uint8_t *)malloc(storage_size);
        if (queue_storage == NULL) {
            Serial.printf("[%s] 内存申请失败！离线缓存模块无法启动\n", TAG);
            return;
        }
    }

    // 2. 创建静态队列
    StaticQueue_t *queue_struct = (StaticQueue_t *)malloc(sizeof(StaticQueue_t));
    offline_queue = xQueueCreateStatic(QUEUE_MAX_LEN, sizeof(IndustrialDataPacket), queue_storage, queue_struct);

    if (offline_queue != NULL) {
        // 3. 启动独立的补发任务 (低优先级 5)
        xTaskCreatePinnedToCore(retransmit_task, "retransmit_task", 4096, NULL, 5, NULL, 0);
        is_module_initialized = true;
        Serial.printf("[%s] 离线缓存模块已启动 (PSRAM 1000包)\n", TAG);
    }
}

/**
 * 外部调用的唯一发送入口
 */
int dispatch_data(IndustrialDataPacket *packet) {
    // 1. 尝试实时发送
    int err = sendPacket(packet);
    
    // 2. 发送成功直接返回
    if (err >= 0) return 0;

    // 3. 发送失败且模块已就绪，则存入队列
    if (is_module_initialized && offline_queue != NULL) {
        // 如果队列满了，先弹出一个最老的丢弃
        if (uxQueueMessagesWaiting(offline_queue) >= QUEUE_MAX_LEN) {
            IndustrialDataPacket dummy;
            xQueueReceive(offline_queue, &dummy, 0);
        }
        // 将新数据存入队尾
        if (xQueueSendToBack(offline_queue, packet, 0) == pdPASS) {
            return 1; 
        }
    }

    return -1; // 彻底失败
}
