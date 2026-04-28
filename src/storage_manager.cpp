#include "storage_manager.h"
#include "network_service.h"
#include <Arduino.h>
#include <cstring>

static const char *TAG = "STORAGE_MGR";

// ----------------------------------------------------
// 波形长包离线队列（专家模式断网时用）
// ----------------------------------------------------
static QueueHandle_t offline_queue = NULL;
static bool is_module_initialized = false;
static const int QUEUE_MAX_LEN = 1000;

// ----------------------------------------------------
// 特征短包离线队列（巡检模式断网时用）
// ----------------------------------------------------
// 为什么特征包要单独搞一个队列？
// 因为 FeatureDataPacket 只有几十字节，
// 而 IndustrialDataPacket 有 784 字节！
// 同样 8MB PSRAM：
//   波形包：8MB / 784B ≈ 10000 包 ≈ 几小时
//   特征包：8MB / 42B ≈ 190000 包 ≈ 数天到数月！
// 这就是"只存特征不存波形"的威力——
// 就像"只记账单总额"比"保留每张小票"省空间一万倍。
static QueueHandle_t feature_offline_queue = NULL;
static const int FEATURE_QUEUE_MAX_LEN = 50000;

static void retransmit_task(void *pvParameters) {
    IndustrialDataPacket cached_packet;
    FeatureDataPacket cached_feature;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));

        // 优先重传特征短包（体积小，容易发出去）
        if (feature_offline_queue != NULL && uxQueueMessagesWaiting(feature_offline_queue) > 0) {
            if (xQueueReceive(feature_offline_queue, &cached_feature, 0) == pdPASS) {
                cached_feature.packet_type = PACKET_TYPE_FEATURE | PACKET_RETRANSMIT_FLAG;
                int err = sendFeaturePacket(&cached_feature);
                if (err < 0) {
                    xQueueSendToFront(feature_offline_queue, &cached_feature, 0);
                }
            }
        }

        // 再重传波形长包
        if (offline_queue != NULL && uxQueueMessagesWaiting(offline_queue) > 0) {
            if (xQueueReceive(offline_queue, &cached_packet, 0) == pdPASS) {
                cached_packet.packet_type = PACKET_TYPE_RAW | PACKET_RETRANSMIT_FLAG;
                int err = sendPacket(&cached_packet);
                if (err < 0) {
                    xQueueSendToFront(offline_queue, &cached_packet, 0);
                }
            }
        }
    }
}

void init_storage_manager(void) {
    if (is_module_initialized) return;

    // 1. 波形长包队列（PSRAM）
    size_t storage_size = QUEUE_MAX_LEN * sizeof(IndustrialDataPacket);
    uint8_t *queue_storage = NULL;
    if (psramFound()) {
        queue_storage = (uint8_t *)ps_malloc(storage_size);
    }
    if (queue_storage == NULL) {
        queue_storage = (uint8_t *)malloc(storage_size);
        if (queue_storage == NULL) {
            Serial.printf("[%s] 波形队列内存申请失败!\n", TAG);
            return;
        }
    }
    StaticQueue_t *queue_struct = (StaticQueue_t *)malloc(sizeof(StaticQueue_t));
    offline_queue = xQueueCreateStatic(QUEUE_MAX_LEN, sizeof(IndustrialDataPacket), queue_storage, queue_struct);

    // 2. 特征短包队列（PSRAM）—— 核心升级！
    // 特征包极小（约 42 字节），50000 个也才约 2MB
    // 断网时能存好几个月的巡检数据！
    size_t feature_storage_size = FEATURE_QUEUE_MAX_LEN * sizeof(FeatureDataPacket);
    uint8_t *feature_queue_storage = NULL;
    if (psramFound()) {
        feature_queue_storage = (uint8_t *)ps_malloc(feature_storage_size);
    }
    if (feature_queue_storage == NULL) {
        feature_queue_storage = (uint8_t *)malloc(feature_storage_size);
        if (feature_queue_storage == NULL) {
            Serial.printf("[%s] 特征队列内存申请失败!\n", TAG);
        }
    }

    if (feature_queue_storage != NULL) {
        StaticQueue_t *feature_queue_struct = (StaticQueue_t *)malloc(sizeof(StaticQueue_t));
        feature_offline_queue = xQueueCreateStatic(FEATURE_QUEUE_MAX_LEN, sizeof(FeatureDataPacket),
                                                    feature_queue_storage, feature_queue_struct);
    }

    if (offline_queue != NULL) {
        xTaskCreatePinnedToCore(retransmit_task, "retransmit_task", 4096, NULL, 5, NULL, 0);
        is_module_initialized = true;
        Serial.printf("[%s] 离线缓存已启动 (波形:%d包, 特征:%d包)\n",
                      TAG, QUEUE_MAX_LEN, FEATURE_QUEUE_MAX_LEN);
    }
}

int dispatch_data(IndustrialDataPacket *packet) {
    int err = sendPacket(packet);
    if (err >= 0) return 0;

    if (is_module_initialized && offline_queue != NULL) {
        if (uxQueueMessagesWaiting(offline_queue) >= QUEUE_MAX_LEN) {
            IndustrialDataPacket dummy;
            xQueueReceive(offline_queue, &dummy, 0);
        }
        if (xQueueSendToBack(offline_queue, packet, 0) == pdPASS) {
            return 1;
        }
    }

    return -1;
}

int dispatch_feature(FeatureDataPacket *packet) {
    if (feature_offline_queue == NULL) return -1;

    if (uxQueueMessagesWaiting(feature_offline_queue) >= FEATURE_QUEUE_MAX_LEN) {
        FeatureDataPacket dummy;
        xQueueReceive(feature_offline_queue, &dummy, 0);
    }
    if (xQueueSendToBack(feature_offline_queue, packet, 0) == pdPASS) {
        return 1;
    }

    return -1;
}
