/**
 * @file sensor_driver.cpp
 * @brief ICM-42607-P sensor driver v3.1
 *        所有寄存器地址来自 DS-000417 Rev 1.2 数据手册
 */

#include "sensor_driver.h"
#include "config_manager.h"
#include <SPI.h>
#include <Arduino.h>

static const char *TAG = "SENSOR";

static bool sensor_initialized = false;
static float accel_sensitivity = 16384.0f;
static float gyro_sensitivity = 131.0f;
static SPISettings spiSettings(4000000, MSBFIRST, SPI_MODE0);

// =====================================================
// SPI 互斥锁
// =====================================================
static SemaphoreHandle_t spi_mutex = NULL;

void spi_mutex_init(void) {
    spi_mutex = xSemaphoreCreateMutex();
}

static bool spi_lock(void) {
    if (spi_mutex) return xSemaphoreTake(spi_mutex, pdMS_TO_TICKS(SPI_MUTEX_TIMEOUT_MS)) == pdTRUE;
    return true;
}

static void spi_unlock(void) {
    if (spi_mutex) xSemaphoreGive(spi_mutex);
}

// =====================================================
// 不加锁的内部 SPI 函数
// =====================================================
static void _write_reg_unlocked(uint8_t reg, uint8_t value) {
    digitalWrite(PIN_SPI_CS, LOW);
    SPI.transfer(reg & 0x7F);
    SPI.transfer(value);
    digitalWrite(PIN_SPI_CS, HIGH);
}

static uint8_t _read_reg_unlocked(uint8_t reg) {
    digitalWrite(PIN_SPI_CS, LOW);
    SPI.transfer(reg | 0x80);
    uint8_t result = SPI.transfer(0x00);
    digitalWrite(PIN_SPI_CS, HIGH);
    return result;
}

// =====================================================
// 带锁的公共 SPI 函数
// =====================================================
void sensor_write_reg(uint8_t reg, uint8_t value) {
    spi_lock();
    _write_reg_unlocked(reg, value);
    spi_unlock();
}

uint8_t sensor_read_reg(uint8_t reg) {
    spi_lock();
    uint8_t val = _read_reg_unlocked(reg);
    spi_unlock();
    return val;
}

// =====================================================
// MREG 间接访问 — 参照对比报告和数据手册
// 写: BLK_SEL_W → MADDR_W → M_W (每次等待 10us)
// 读: BLK_SEL_R → MADDR_R → 等待 10us → M_R → 等待 10us
// =====================================================
void sensor_mreg_write(uint8_t blk_sel, uint8_t maddr, uint8_t value) {
    // 最多重试 3 次（MREG 写入在电源状态变化后可能失败）
    for (int attempt = 0; attempt < 3; attempt++) {
        spi_lock();
        _write_reg_unlocked(ICM42607_REG_BLK_SEL_W, blk_sel);
        delayMicroseconds(20);
        _write_reg_unlocked(ICM42607_REG_MADDR_W, maddr);
        delayMicroseconds(20);
        _write_reg_unlocked(ICM42607_REG_M_W, value);
        delayMicroseconds(20);
        _write_reg_unlocked(ICM42607_REG_BLK_SEL_W, 0x00);
        spi_unlock();
        delay(5);

        uint8_t readback = sensor_mreg_read(blk_sel, maddr);
        if (readback == value) {
            Serial.printf("[MREG] WRITE blk=0x%02X addr=0x%02X val=0x%02X → readback=0x%02X OK (attempt %d)\n",
                          blk_sel, maddr, value, readback, attempt + 1);
            return;
        }
        Serial.printf("[MREG] WRITE blk=0x%02X addr=0x%02X val=0x%02X → readback=0x%02X FAIL (attempt %d), retrying...\n",
                      blk_sel, maddr, value, readback, attempt + 1);
        delay(10);
    }
    Serial.printf("[MREG] WRITE blk=0x%02X addr=0x%02X val=0x%02X → FINAL FAIL after 3 attempts\n",
                  blk_sel, maddr, value);
}

uint8_t sensor_mreg_read(uint8_t blk_sel, uint8_t maddr) {
    spi_lock();
    _write_reg_unlocked(ICM42607_REG_BLK_SEL_R, blk_sel);
    delayMicroseconds(10);
    _write_reg_unlocked(ICM42607_REG_MADDR_R, maddr);
    delayMicroseconds(10);
    uint8_t val = _read_reg_unlocked(ICM42607_REG_M_R);
    delayMicroseconds(10);
    _write_reg_unlocked(ICM42607_REG_BLK_SEL_R, 0x00);
    spi_unlock();
    return val;
}

// =====================================================
// 传感器基础初始化
// =====================================================
bool sensor_init(void) {
    SPI.begin(PIN_SPI_SCK, PIN_SPI_MISO, PIN_SPI_MOSI, PIN_SPI_CS);
    SPI.setDataMode(SPI_MODE0);
    SPI.setBitOrder(MSBFIRST);

    pinMode(PIN_SPI_CS, OUTPUT);
    digitalWrite(PIN_SPI_CS, HIGH);
    delay(100);

    // 1. 软件复位 — DEVICE_CONFIG (0x00) bit0
    _write_reg_unlocked(ICM42607_REG_DEVICE_CONFIG, 0x01);
    delay(100);

    // 2. 诊断: 读取复位后的寄存器值
    uint8_t dev_cfg = sensor_read_reg(ICM42607_REG_DEVICE_CONFIG);
    uint8_t pwr_mg  = sensor_read_reg(ICM42607_REG_PWR_MGMT0);
    uint8_t fifo_cfg = sensor_read_reg(ICM42607_REG_FIFO_CONFIG);
    Serial.printf("[%s] DIAG: DEVICE_CONFIG(0x00)=0x%02X PWR_MGMT0(0x1F)=0x%02X FIFO_CONFIG(0x04)=0x%02X\n",
                  TAG, dev_cfg, pwr_mg, fifo_cfg);

    // 3. 开启 IDLE 位保持内部 RC 振荡器运行
    //    PWR_MGMT0 (0x1F) bit4: IDLE=1 → 即使传感器关闭也保持时钟
    //    对比报告: "置 1 时强制保持 RC 振荡器上电，即使加速度计和陀螺仪均关闭"
    _write_reg_unlocked(ICM42607_REG_PWR_MGMT0, 0x10);  // IDLE=1
    delay(10);

    // 4. 等待 MCLK_RDY — DEVICE_CONFIG (0x00) bit3
    int clk_retry = 0;
    while (clk_retry < 100) {
        uint8_t cfg = sensor_read_reg(ICM42607_REG_DEVICE_CONFIG);
        if (cfg & 0x08) {
            Serial.printf("[%s] MCLK_RDY OK after %dms (DEVICE_CONFIG=0x%02X)\n",
                          TAG, clk_retry * 10, cfg);
            break;
        }
        delay(10);
        clk_retry++;
    }
    if (clk_retry >= 100) {
        Serial.printf("[%s] WARNING: MCLK_RDY timeout! DEVICE_CONFIG=0x%02X\n",
                      TAG, sensor_read_reg(ICM42607_REG_DEVICE_CONFIG));
    }

    // 5. Check WHO_AM_I
    uint8_t who_am_i = sensor_read_reg(ICM42607_REG_WHO_AM_I);
    if (who_am_i != ICM42607_WHO_AM_I_VALUE) {
        Serial.printf("[%s] WHO_AM_I error: 0x%02X (expected 0x%02X)\n",
                      TAG, who_am_i, ICM42607_WHO_AM_I_VALUE);
        return false;
    }
    Serial.printf("[%s] ICM-42607-P detected (WHO_AM_I = 0x%02X)\n", TAG, who_am_i);

    // 5.1 诊断: 测试直接寄存器写入
    // INT_CONFIG (0x02): 测试写入 0x03 (推挽+高有效)
    _write_reg_unlocked(ICM42607_REG_INT_CONFIG, 0x03);
    delayMicroseconds(10);
    uint8_t int_cfg_test = _read_reg_unlocked(ICM42607_REG_INT_CONFIG);
    Serial.printf("[%s] DIAG: INT_CONFIG write 0x03 → readback=0x%02X %s\n",
                  TAG, int_cfg_test, (int_cfg_test == 0x03) ? "OK" : "FAIL");

    // 测试 INT_SOURCE0 (0x2B)
    _write_reg_unlocked(ICM42607_REG_INT_SOURCE0, 0x04);
    delayMicroseconds(10);
    uint8_t int_src_test = _read_reg_unlocked(ICM42607_REG_INT_SOURCE0);
    Serial.printf("[%s] DIAG: INT_SOURCE0 write 0x04 → readback=0x%02X %s\n",
                  TAG, int_src_test, (int_src_test == 0x04) ? "OK" : "FAIL");

    // 测试 FIFO_CONFIG2 (0x29) 水位低字节
    _write_reg_unlocked(ICM42607_REG_FIFO_CONFIG2, 0xAA);
    delayMicroseconds(10);
    uint8_t fifo_cfg2_test = _read_reg_unlocked(ICM42607_REG_FIFO_CONFIG2);
    Serial.printf("[%s] DIAG: FIFO_CONFIG2 write 0xAA → readback=0x%02X %s\n",
                  TAG, fifo_cfg2_test, (fifo_cfg2_test == 0xAA) ? "OK" : "FAIL");
    // 恢复
    _write_reg_unlocked(ICM42607_REG_FIFO_CONFIG2, 0x00);

    // MREG 配置必须在 PWR_MGMT0=0x00（reset 默认）时完成
    // PWR_MGMT0=0x02（仅 accel LN）会导致 MREG 写入失败（ICM-42607 硬件特性）
    // 1. 禁用 APEX — SENSOR_CONFIG3 (MREG1, 0x06) bit6
    sensor_mreg_write(0x00, MREG1_SENSOR_CONFIG3, SENSOR_CONFIG3_APEX_DISABLE);
    Serial.printf("[%s] APEX disabled, FIFO expanded to 2.25KB\n", TAG);

    // 2. 启用加速度计 FIFO — FIFO_CONFIG5 (MREG1, 0x01) bit0
    sensor_mreg_write(0x00, MREG1_FIFO_CONFIG5, FIFO_CONFIG5_ACCEL_EN);

    // Apply config (ODR/量程)
    sensor_configure(g_config.accel_fs, g_config.gyro_fs,
                     g_config.accel_odr, g_config.gyro_odr);

    // 最后才设电源模式（MREG 配置已完成）
    // 必须用 0x0F（gyro+accel LN），0x02 会重置 MREG 寄存器（ICM-42607 硬件特性）
    _write_reg_unlocked(ICM42607_REG_PWR_MGMT0, 0x0F);
    delayMicroseconds(200);

    sensor_initialized = true;
    Serial.printf("[%s] Sensor init done\n", TAG);
    return true;
}

void sensor_configure(uint8_t accel_fs, uint8_t gyro_fs,
                      uint8_t accel_odr, uint8_t gyro_odr) {
    spi_lock();
    _write_reg_unlocked(ICM42607_REG_GYRO_CONFIG0, (gyro_fs << 5) | gyro_odr);
    _write_reg_unlocked(ICM42607_REG_ACCEL_CONFIG0, (accel_fs << 5) | accel_odr);
    spi_unlock();

    accel_sensitivity = sensor_get_accel_sensitivity(accel_fs);
    gyro_sensitivity = sensor_get_gyro_sensitivity(gyro_fs);
}

// =====================================================
// FIFO 初始化 — 数据手册确认的正确流程
// =====================================================
bool sensor_init_fifo(uint16_t watermark) {
    if (!sensor_initialized) {
        Serial.printf("[%s] ERROR: sensor not initialized\n", TAG);
        return false;
    }

    spi_lock();

    // 1. 旁路 FIFO 清空残留数据
    _write_reg_unlocked(ICM42607_REG_FIFO_CONFIG1,
                        FIFO_CONFIG1_STREAM | FIFO_CONFIG1_BYPASS);
    delayMicroseconds(100);

    // 2. 配置中断引脚: 推挽、高有效
    _write_reg_unlocked(ICM42607_REG_INT_CONFIG,
                        INT_CONFIG_INT1_PUSH_PULL | INT_CONFIG_INT1_POLARITY_HIGH);

    // 3. 路由 FIFO 水位中断到 INT1 — INT_SOURCE0 (0x2B)
    _write_reg_unlocked(ICM42607_REG_INT_SOURCE0, INT_SOURCE0_FIFO_THS_INT1_EN);

    // 4. 设置 FIFO 水位阈值 — FIFO_CONFIG2 (0x29) + FIFO_CONFIG3 (0x2A)
    uint16_t wtm_bytes = watermark * FIFO_BYTES_PER_SAMPLE;
    _write_reg_unlocked(ICM42607_REG_FIFO_CONFIG2, wtm_bytes & 0xFF);          // [7:0]
    _write_reg_unlocked(ICM42607_REG_FIFO_CONFIG3, (wtm_bytes >> 8) & 0x0F);   // [11:8]

    // 5. 配置 FIFO 模式: stream — FIFO_CONFIG (0x04) bit[7:6]=00
    _write_reg_unlocked(ICM42607_REG_FIFO_CONFIG, FIFO_CONFIG_MODE_STREAM);

    // FIFO_CONFIG5 (accel_en) 已在 sensor_init() 中通过 MREG 写入完成

    // 6. 解除 FIFO 旁路 — FIFO_CONFIG1 (0x28) bit0=0
    _write_reg_unlocked(ICM42607_REG_FIFO_CONFIG1,
                        FIFO_CONFIG1_STREAM | FIFO_CONFIG1_NORMAL);

    // 7. 中断引脚配置 — 传感器唤醒后重试
    //    INT_CONFIG (0x02): 推挽(bit1=1) + 高有效(bit0=1)
    delay(1);
    _write_reg_unlocked(ICM42607_REG_INT_CONFIG,
                        INT_CONFIG_INT1_PUSH_PULL | INT_CONFIG_INT1_POLARITY_HIGH);
    delayMicroseconds(10);

    // 8. 等待 FIFO 稳定
    delayMicroseconds(200);

    // 9. 寄存器回读诊断
    uint8_t fifo_cfg_r   = _read_reg_unlocked(ICM42607_REG_FIFO_CONFIG);
    uint8_t fifo_cfg1_r  = _read_reg_unlocked(ICM42607_REG_FIFO_CONFIG1);
    uint8_t fifo_cfg2_r  = _read_reg_unlocked(ICM42607_REG_FIFO_CONFIG2);
    uint8_t fifo_cfg3_r  = _read_reg_unlocked(ICM42607_REG_FIFO_CONFIG3);
    uint8_t int_cfg_r    = _read_reg_unlocked(ICM42607_REG_INT_CONFIG);
    uint8_t int_src_r    = _read_reg_unlocked(ICM42607_REG_INT_SOURCE0);
    uint8_t int_st_r     = _read_reg_unlocked(ICM42607_REG_INT_STATUS);

    spi_unlock();

    // FIFO_CONFIG5 需要间接读取
    uint8_t fifo_cfg5_r = sensor_mreg_read(0x00, MREG1_FIFO_CONFIG5);

    // 读 FIFO 计数 (注意: 必须先读 COUNTL!)
    uint16_t fifo_cnt = ((uint16_t)sensor_read_reg(ICM42607_REG_FIFO_COUNTH) << 8)
                       | sensor_read_reg(ICM42607_REG_FIFO_COUNTL);

    Serial.println("[DIAG] === FIFO REG READBACK ===");
    Serial.printf("[DIAG] FIFO_CONFIG(0x04)=0x%02X mode=%d\n",
                  fifo_cfg_r, (fifo_cfg_r >> 6) & 0x03);
    Serial.printf("[DIAG] FIFO_CONFIG1(0x28)=0x%02X bypass=%d mode=%d\n",
                  fifo_cfg1_r, fifo_cfg1_r & 1, (fifo_cfg1_r >> 1) & 1);
    Serial.printf("[DIAG] FIFO_CONFIG2(0x29)=0x%02X CONFIG3(0x2A)=0x%02X\n",
                  fifo_cfg2_r, fifo_cfg3_r);
    Serial.printf("[DIAG] FIFO_CONFIG5(MREG1)=0x%02X accel_en=%d gyro_en=%d hires=%d\n",
                  fifo_cfg5_r, fifo_cfg5_r & 1, (fifo_cfg5_r >> 1) & 1,
                  (fifo_cfg5_r >> 3) & 1);
    Serial.printf("[DIAG] INT_CONFIG(0x02)=0x%02X INT_SOURCE0(0x2B)=0x%02X\n",
                  int_cfg_r, int_src_r);
    Serial.printf("[DIAG] INT_STATUS(0x3A)=0x%02X (ths=%d full=%d)\n",
                  int_st_r, (int_st_r >> 2) & 1, (int_st_r >> 1) & 1);
    Serial.printf("[DIAG] FIFO_COUNT=%d bytes (%d samples)\n",
                  fifo_cnt, fifo_cnt / FIFO_BYTES_PER_SAMPLE);
    Serial.printf("[DIAG] Watermark=%d samples (%d bytes)\n", watermark, wtm_bytes);
    Serial.println("[DIAG] === END ===");
    Serial.flush();

    Serial.printf("[%s] FIFO init done: stream, accel_en, WTM=%d\n", TAG, watermark);
    return true;
}

// =====================================================
// FIFO 字节数读取 — 注意: 必须先读 COUNTL!
// =====================================================
uint16_t sensor_fifo_level(void) {
    spi_lock();
    uint8_t cnt_l = _read_reg_unlocked(ICM42607_REG_FIFO_COUNTL);  // 先读低位,锁定
    uint8_t cnt_h = _read_reg_unlocked(ICM42607_REG_FIFO_COUNTH);  // 再读高位
    spi_unlock();
    uint16_t bytes = ((uint16_t)cnt_h << 8) | cnt_l;
    return bytes / FIFO_BYTES_PER_SAMPLE;
}

// =====================================================
// FIFO 批量读取 — 从 FIFO_DATA (0x3F) 连续读取
// =====================================================
uint16_t sensor_fifo_burst_read(int16_t *out, uint16_t max_samples) {
    spi_lock();

    // 先读 FIFO 计数
    uint8_t cnt_l = _read_reg_unlocked(ICM42607_REG_FIFO_COUNTL);
    uint8_t cnt_h = _read_reg_unlocked(ICM42607_REG_FIFO_COUNTH);
    uint16_t fifo_bytes = ((uint16_t)cnt_h << 8) | cnt_l;
    uint16_t available = fifo_bytes / FIFO_BYTES_PER_SAMPLE;

    if (available == 0) {
        spi_unlock();
        return 0;
    }

    uint16_t to_read = (available < max_samples) ? available : max_samples;

    // Burst read from FIFO_DATA (0x3F)
    SPI.beginTransaction(spiSettings);
    digitalWrite(PIN_SPI_CS, LOW);
    SPI.transfer(ICM42607_REG_FIFO_DATA | 0x80);

    uint16_t idx = 0;
    for (uint16_t i = 0; i < to_read; i++) {
        // Packet 1 (仅加速度计): 8 字节
        // [0] header, [1] X_H, [2] X_L, [3] Y_H, [4] Y_L, [5] Z_H, [6] Z_L, [7] temp
        uint8_t header = SPI.transfer(0x00);
        uint8_t xh = SPI.transfer(0x00);
        uint8_t xl = SPI.transfer(0x00);
        uint8_t yh = SPI.transfer(0x00);
        uint8_t yl = SPI.transfer(0x00);
        uint8_t zh = SPI.transfer(0x00);
        uint8_t zl = SPI.transfer(0x00);
        uint8_t temp = SPI.transfer(0x00);

        out[idx++] = (int16_t)((xh << 8) | xl);
        out[idx++] = (int16_t)((yh << 8) | yl);
        out[idx++] = (int16_t)((zh << 8) | zl);
    }

    digitalWrite(PIN_SPI_CS, HIGH);
    SPI.endTransaction();

    spi_unlock();
    return to_read;
}

// =====================================================
// 数据读取 (单次, 带锁)
// =====================================================
void sensor_read_accel(float *x, float *y, float *z) {
    uint8_t buffer[6];
    spi_lock();
    SPI.beginTransaction(spiSettings);
    digitalWrite(PIN_SPI_CS, LOW);
    SPI.transfer(ICM42607_REG_ACCEL_DATA_X1 | 0x80);
    for (int i = 0; i < 6; i++) buffer[i] = SPI.transfer(0x00);
    digitalWrite(PIN_SPI_CS, HIGH);
    SPI.endTransaction();
    spi_unlock();

    int16_t raw_x = (int16_t)((buffer[0] << 8) | buffer[1]);
    int16_t raw_y = (int16_t)((buffer[2] << 8) | buffer[3]);
    int16_t raw_z = (int16_t)((buffer[4] << 8) | buffer[5]);

    *x = raw_x / accel_sensitivity;
    *y = raw_y / accel_sensitivity;
    *z = raw_z / accel_sensitivity;
}

void sensor_read_gyro(float *x, float *y, float *z) {
    uint8_t buffer[6];
    spi_lock();
    SPI.beginTransaction(spiSettings);
    digitalWrite(PIN_SPI_CS, LOW);
    SPI.transfer(ICM42607_REG_GYRO_DATA_X1 | 0x80);
    for (int i = 0; i < 6; i++) buffer[i] = SPI.transfer(0x00);
    digitalWrite(PIN_SPI_CS, HIGH);
    SPI.endTransaction();
    spi_unlock();

    int16_t raw_x = (int16_t)((buffer[0] << 8) | buffer[1]);
    int16_t raw_y = (int16_t)((buffer[2] << 8) | buffer[3]);
    int16_t raw_z = (int16_t)((buffer[4] << 8) | buffer[5]);

    *x = raw_x / gyro_sensitivity;
    *y = raw_y / gyro_sensitivity;
    *z = raw_z / gyro_sensitivity;
}

float sensor_read_temp(void) {
    uint8_t buffer[2];
    spi_lock();
    SPI.beginTransaction(spiSettings);
    digitalWrite(PIN_SPI_CS, LOW);
    SPI.transfer(ICM42607_REG_TEMP_DATA1 | 0x80);
    buffer[0] = SPI.transfer(0x00);
    buffer[1] = SPI.transfer(0x00);
    digitalWrite(PIN_SPI_CS, HIGH);
    SPI.endTransaction();
    spi_unlock();

    int16_t raw_temp = (int16_t)((buffer[0] << 8) | buffer[1]);
    return (raw_temp / 132.48f) + 25.0f;
}

bool sensor_data_ready(void) {
    return (sensor_read_reg(ICM42607_REG_INT_STATUS_DRDY) & 0x01) != 0;
}

void sensor_enter_low_power(void) {
    sensor_write_reg(ICM42607_REG_PWR_MGMT0, 0x00);
}

void sensor_wakeup(void) {
    sensor_write_reg(ICM42607_REG_PWR_MGMT0, 0x0F);  // gyro+accel LN（必须保持 0x0F，否则 MREG 重置）
    delay(100);
}

bool sensor_self_test(void) {
    float x, y, z;
    sensor_read_accel(&x, &y, &z);
    return (fabsf(z) > 0.5f);
}

float sensor_get_accel_sensitivity(uint8_t fs) {
    switch (fs) {
        case ACCEL_FS_2G:  return 16384.0f;
        case ACCEL_FS_4G:  return 8192.0f;
        case ACCEL_FS_8G:  return 4096.0f;
        case ACCEL_FS_16G: return 2048.0f;
        default:           return 16384.0f;
    }
}

float sensor_get_gyro_sensitivity(uint8_t fs) {
    switch (fs) {
        case GYRO_FS_250DPS:  return 131.0f;
        case GYRO_FS_500DPS:  return 65.5f;
        case GYRO_FS_1000DPS: return 32.8f;
        case GYRO_FS_2000DPS: return 16.4f;
        default:              return 131.0f;
    }
}
