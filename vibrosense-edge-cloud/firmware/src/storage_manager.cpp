/**
 * @file storage_manager.cpp
 * @brief 存储管理模块实现
 * @version 2.0
 */

#include "storage_manager.h"
#include "config_manager.h"
#include "time_sync.h"
#include <LittleFS.h>
#include <Arduino.h>
#include <vector>
#include <algorithm>

static const char *TAG = "STORAGE";

static const size_t STORAGE_WRITE_RESERVE_BYTES = 8192;

static bool storage_has_space(size_t required_bytes) {
    const size_t total = LittleFS.totalBytes();
    const size_t used = LittleFS.usedBytes();
    return total > used && (total - used) >= required_bytes + STORAGE_WRITE_RESERVE_BYTES;
}

static void storage_prepare_write_space(const char *current_path, size_t required_bytes) {
    if (storage_has_space(required_bytes)) return;

    // Clean expired files before appending to a nearly-full LittleFS volume.
    storage_cleanup_old_files();
    if (storage_has_space(required_bytes)) return;

    // A fast validation interval can fill the small filesystem in hours. Keep
    // telemetry alive by rotating the current file when no older file remains.
    if (current_path && LittleFS.exists(current_path)) {
        Serial.printf("[%s] 空间不足，滚动当前历史文件: %s\n", TAG, current_path);
        LittleFS.remove(current_path);
    }
}

// =====================================================
// 公共接口实现
// =====================================================

bool storage_init(void) {
    // 挂载 LittleFS
    if (!LittleFS.begin(true)) {
        Serial.printf("[%s] LittleFS 挂载失败!\n", TAG);
        return false;
    }

    // 创建数据目录
    if (!LittleFS.exists(DATA_DIR)) {
        LittleFS.mkdir(DATA_DIR);
        Serial.printf("[%s] 创建数据目录: %s\n", TAG, DATA_DIR);
    }

    // 打印存储信息
    size_t total_kb, used_kb;
    storage_get_usage(&total_kb, &used_kb);
    Serial.printf("[%s] LittleFS 已挂载: 总计 %d KB, 已用 %d KB\n", TAG, total_kb, used_kb);

    return true;
}

bool storage_write_csv_row(const CSVDataRow *row) {
    if (!row) return false;

    char date[9];
    storage_get_current_date(date);

    char filepath[32];
    snprintf(filepath, sizeof(filepath), CSV_FILE_FORMAT, date);

    char line[256];
    snprintf(line, sizeof(line), "%s,%.4f,%.4f,%.4f,%.1f,%.4f,%.4f,%.4f,%.1f,%.4f,%.4f,%.4f,%.1f,%d,%.1f\n",
             row->timestamp,
             row->x_velocity, row->x_kurtosis, row->x_accel_peak, row->x_disp_p2p,
             row->y_velocity, row->y_kurtosis, row->y_accel_peak, row->y_disp_p2p,
             row->z_velocity, row->z_kurtosis, row->z_accel_peak, row->z_disp_p2p,
             row->alarm_status,
             row->temperature);

    storage_prepare_write_space(filepath, strlen(line));

    File file = LittleFS.open(filepath, "a");
    if (!file) {
        Serial.printf("[%s] 无法打开文件: %s\n", TAG, filepath);
        return false;
    }

    const size_t written = file.print(line);
    file.close();
    if (written != strlen(line)) {
        Serial.printf("[%s] 历史数据写入不完整: %u/%u\n", TAG,
                      (unsigned)written, (unsigned)strlen(line));
        return false;
    }

    // 每 60 次写入清理一次（约 1 小时），避免每次写 CSV 都遍历目录
    static uint16_t write_count = 0;
    if (++write_count >= 60) {
        write_count = 0;
        storage_cleanup_old_files();
    }

    return true;
}

size_t storage_read_csv_by_date(const char *date, char *buffer, size_t max_len) {
    if (!date || !buffer || max_len == 0) {
        return 0;
    }

    char filepath[32];
    snprintf(filepath, sizeof(filepath), CSV_FILE_FORMAT, date);

    if (!LittleFS.exists(filepath)) {
        return 0;
    }

    File file = LittleFS.open(filepath, "r");
    if (!file) {
        return 0;
    }

    size_t bytes_read = file.readBytes(buffer, max_len - 1);
    buffer[bytes_read] = '\0';
    file.close();

    return bytes_read;
}

size_t storage_read_all_history(char *buffer, size_t max_len) {
    if (!buffer || max_len == 0) {
        return 0;
    }

    size_t total_read = 0;
    buffer[0] = '\0';

    // CSV 头部
    const char *header = "timestamp,x_velocity,x_kurtosis,x_accel_peak,x_disp_p2p,y_velocity,y_kurtosis,y_accel_peak,y_disp_p2p,z_velocity,z_kurtosis,z_accel_peak,z_disp_p2p,alarm_status,temperature\n";
    size_t header_len = strlen(header);
    if (header_len < max_len) {
        strcat(buffer, header);
        total_read += header_len;
    }

    // 遍历数据目录
    File root = LittleFS.open(DATA_DIR, "r");
    if (!root) {
        return total_read;
    }

    File file = root.openNextFile();
    while (file && total_read < max_len - 1) {
        // Filter by filename instead of calling File::isDirectory(); on a
        // nearly-full LittleFS volume that metadata call can trap in ROM.
        if (String(file.name()).endsWith(".csv")) {
            // 读取文件内容
            size_t file_size = file.size();
            if (total_read + file_size < max_len - 1) {
                while (file.available() && total_read < max_len - 1) {
                    buffer[total_read++] = file.read();
                }
                buffer[total_read] = '\0';
            }
        }
        file = root.openNextFile();
    }

    return total_read;
}

void storage_cleanup_old_files(void) {
    // 获取所有 CSV 文件并按日期排序
    std::vector<String> files;

    File root = LittleFS.open(DATA_DIR, "r");
    if (!root) {
        return;
    }

    File file = root.openNextFile();
    while (file) {
        // Avoid File::isDirectory() on a nearly-full LittleFS directory. The
        // previous call path could enter the ESP32 integer-divide-by-zero trap.
        String path = String(file.name());
        if (path.endsWith(".csv")) {
            files.push_back(path);
        }
        file = root.openNextFile();
    }

    // 按文件名（日期）排序
    std::sort(files.begin(), files.end());

    // 删除超过 7 天的文件
    while (files.size() > MAX_STORAGE_DAYS) {
        const String filepath = files[0];
        LittleFS.remove(filepath);
        Serial.printf("[%s] 删除旧文件: %s\n", TAG, filepath.c_str());
        files.erase(files.begin());
    }
}

void storage_get_current_date(char *buffer) {
    if (g_config.time_valid) {
        // 使用真实时间
        struct tm timeinfo;
        if (getLocalTime(&timeinfo)) {
            strftime(buffer, 9, "%Y%m%d", &timeinfo);
            return;
        }
    }

    // 时间无效，使用 1970-01-01
    strcpy(buffer, "19700101");
}

void storage_get_timestamp(char *buffer) {
    if (g_config.time_valid) {
        // 使用真实时间
        struct tm timeinfo;
        if (getLocalTime(&timeinfo)) {
            strftime(buffer, 20, "%Y-%m-%d %H:%M:%S", &timeinfo);
            return;
        }
    }

    // 时间无效，使用 1970-01-01
    strcpy(buffer, "1970-01-01 00:00:00");
}

void storage_get_usage(size_t *total_kb, size_t *used_kb) {
    *total_kb = LittleFS.totalBytes() / 1024;
    *used_kb = LittleFS.usedBytes() / 1024;
}

bool storage_file_exists(const char *path) {
    return LittleFS.exists(path);
}

void storage_list_files(void (*callback)(const char *filename)) {
    File root = LittleFS.open(DATA_DIR, "r");
    if (!root) {
        return;
    }

    File file = root.openNextFile();
    while (file) {
        if (String(file.name()).length() > 0) {
            callback(file.name());
        }
        file = root.openNextFile();
    }
}

void storage_stream_history(Print *out, int max_days, int hours) {
    if (!out || max_days <= 0) {
        return;
    }

    // 收集所有 CSV 文件名并排序
    std::vector<String> files;
    File root = LittleFS.open(DATA_DIR, "r");
    if (!root) {
        return;
    }

    File file = root.openNextFile();
    while (file) {
        String path = String(file.name());
        if (path.endsWith(".csv")) {
            // 提取文件名中的日期部分（去掉路径前缀）
            String name = String(file.name());
            // 文件名格式: /data/YYYYMMDD.csv 或 data/YYYYMMDD.csv
            int slashIdx = name.lastIndexOf('/');
            String datePart = (slashIdx >= 0) ? name.substring(slashIdx + 1) : name;
            datePart.replace(".csv", "");
            files.push_back(datePart);
        }
        file = root.openNextFile();
    }

    // 按日期降序排列（最新的在前）
    std::sort(files.begin(), files.end(), std::greater<String>());

    // 只读取最近 max_days 天的文件
    int daysRead = 0;
    for (const String &dateStr : files) {
        if (daysRead >= max_days) break;

        char filepath[32];
        snprintf(filepath, sizeof(filepath), CSV_FILE_FORMAT, dateStr.c_str());

        File csvFile = LittleFS.open(filepath, "r");
        if (!csvFile) continue;

        // 跳过 CSV 头行
        if (csvFile.available()) {
            csvFile.readStringUntil('\n');
        }

        // 流式输出每一行
        while (csvFile.available()) {
            String line = csvFile.readStringUntil('\n');
            if (line.length() > 0) {
                out->print(line);
                out->print('\n');
            }
        }
        csvFile.close();
        daysRead++;
    }
}
