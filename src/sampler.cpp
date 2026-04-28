#include "sampler.h"
#include <Arduino.h>
#include <SPI.h>
#include "device_defines.h"
#include "config_manager.h"
static const char *TAG = "SAMPLER";

SPIClass *vibSPI = NULL;
const int spiClk = 10000000;

// ----------------------------------------------------
// 调试计数器:定位 valid_samples=0 的根因
// ----------------------------------------------------
uint32_t dbg_fifo_zero = 0;      // FIFO 填充水平=0 的次数
uint32_t dbg_fifo_has_data = 0;  // FIFO 填充水平>0 的次数
uint32_t dbg_tag_pass = 0;       // TAG 校验通过的样本数
uint32_t dbg_tag_fail = 0;       // TAG 校验失败的样本数
uint16_t dbg_last_fifo_fill = 0; // 最近一次 FIFO 填充水平
uint8_t  dbg_last_tag = 0;       // 最近一次读到的 TAG 字节

void initSensor(void){
    delay(10);
    SPI.begin(SCK_PIN ,MISO_PIN ,MOSI_PIN ,CS_VIB_PIN );
    pinMode(CS_VIB_PIN,OUTPUT);
    digitalWrite(CS_VIB_PIN,HIGH);
}

void writeRegister(uint8_t reg,uint8_t value){
    digitalWrite(CS_VIB_PIN,LOW);
    SPI.transfer(reg & 0x7F);
    SPI.transfer(value);
    digitalWrite(CS_VIB_PIN, HIGH);
}

uint8_t readRegister(uint8_t reg){
    digitalWrite(CS_VIB_PIN,LOW);
    SPI.transfer(reg | 0x80);
    uint8_t value = SPI.transfer(0x00);
    digitalWrite(CS_VIB_PIN, HIGH);
    return value;
}

void initsensor_iis3dwb(uint8_t axis_mode) {
    SPI.beginTransaction(SPISettings(10000000, MSBFIRST, SPI_MODE0));

    // 读取 WHO_AM_I 寄存器,验证传感器是否存在
    // IIS3DWB 的 WHO_AM_I = 0x7B(IIS3DWB 有别于 ISM330 系列的 0x6A/0x6B)
    uint8_t who_am_i = readRegister(0x0F);
    Serial.printf("[SENSOR] WHO_AM_I = 0x%02X (预期 0x7B)\n", who_am_i);

    writeRegister(0x12, 0x44);
    delay(10);

    writeRegister(0x10, 0x00);
    delay(5);

    writeRegister(0x0A, 0x00);
    delay(2);

    uint16_t watermark = (axis_mode == 3) ? 128 : 256;
    writeRegister(0x07, watermark & 0xFF);
    writeRegister(0x08, (watermark >> 8) & 0x01);

    writeRegister(0x09, 0x0A);  // FIFO_CTRL3: BDR_XL=0x0A(26.6kHz进FIFO), IIS3DWB只有低4位有效!
    writeRegister(0x0A, 0x06);  // FIFO_CTRL4: FIFO_MODE=110(Stream), ODR_T_BATCH=0, ODR_TS_BATCH=0

    /*
     * 关键配置:INT1_CTRL (0x0D) 寄存器
     * 决定 INT1 引脚输出什么信号
     *
     * IIS3DWB 默认 INT1=DRDY(每 37μs 触发一次)!
     * 这会导致 drain loop 空转 666665 次但读不到数据--
     * 因为 FIFO 在 37μs 内只能写 1 个样点,而 drain 每次读 128 个,
     * FIFO 被瞬间读空,get_fifo_fill_level() 返回 0。
     *
     * 解决方案:配置 INT1 = FIFO_WTM( watermark 中断)
     * 这样 INT1 只在 FIFO 超过阈值(128 样点)时触发,
     * drain loop 每次都有数据可读!
     *
     * Bit 3 = 1: FIFO_WTM_INT1 = 启用 watermark 中断
     * Bit 0 = 0: DRDY_XL      = 禁用数据就绪中断(避免高频空转)
     *
     * 修复:0x0F 是 WHO_AM_I(只读),INT1_CTRL 正确地址是 0x0D
     */
    writeRegister(0x0D, 0x08);

    writeRegister(0x10, 0xA4);
    delay(10);

    // 读取 CTRL1_XL 寄存器,验证传感器是否启动
    uint8_t ctrl1 = readRegister(0x10);
    Serial.printf("[SENSOR] CTRL1_XL = 0x%02X (预期 0xA4+)\n", ctrl1);

    // 修复:initsensor_iis3dwb 之前没有调用 set_sensor_range(),导致量程没有真正写入传感器!
    // 现在调用它,让 CTRL1_XL 的 FS_XL bits 正确配置
    set_sensor_range(currentConfig.range);

    // 再次读取 CTRL1_XL 寄存器,验证量程设置
    ctrl1 = readRegister(0x10);
    Serial.printf("[SENSOR] CTRL1_XL (设置后) = 0x%02X\n", ctrl1);

    // 读取 FIFO 配置寄存器
    uint8_t fifo_ctrl1 = readRegister(0x07);
    uint8_t fifo_ctrl2 = readRegister(0x08);
    uint8_t fifo_ctrl3 = readRegister(0x09);
    uint8_t fifo_ctrl4 = readRegister(0x0A);
    // 注意:0x0D 是 INT1_CTRL，不是 FIFO_CTRL5
    // FIFO_CTRL5 不存在于 IIS3DWB，它是其他场景的遗留命名
    uint8_t int1_ctrl_verify = readRegister(0x0D);
    Serial.printf("[SENSOR] FIFO_CTRL1=0x%02X | FIFO_CTRL2=0x%02X | FIFO_CTRL3=0x%02X | FIFO_CTRL4=0x%02X | INT1_CTRL(0x0D)=0x%02X\n",
                  fifo_ctrl1, fifo_ctrl2, fifo_ctrl3, fifo_ctrl4, int1_ctrl_verify);

    SPI.endTransaction();
}

uint16_t get_fifo_fill_level(void) {
    /*
     * 读取 FIFO 当前填充水平（有多少个有效的 7 字节字）
     *
     * IIS3DWB 的 FIFO_STATUS 寄存器：
     *   FIFO_STATUS1 (0x3A): DIFF_FIFO[7:0]  ← 低8位
     *   FIFO_STATUS2 (0x3B): DIFF_FIFO[8]    ← 最高位(bit 7)，不是 bit 0！
     *
     * 合起来就是一个 9 位数字，告诉你 FIFO 里攒了多少个采样点。
     * 就像看水杯上的刻度线——“现在有几格水”。
     *
     * 修复：之前错用 status2 & 0x01（bit0是溢出标志），
     * 应该用 (status2 >> 7) & 0x01 取 bit7 作为填充水平的最高位。
     */
    uint8_t status1 = readRegister(0x3A);
    uint8_t status2 = readRegister(0x3B);
    uint16_t fill_level = ((uint16_t)((status2 >> 7) & 0x01) << 8) | status1;
    return fill_level;
}

uint16_t read_sensor_fifo_burst(int16_t *out_buffer, uint16_t sample_count, uint8_t axis_mode){
    uint16_t available = get_fifo_fill_level();
    dbg_last_fifo_fill = available;

    if (available == 0) {
        dbg_fifo_zero++;
        return 0;
    }
    dbg_fifo_has_data++;

    uint16_t read_count = (available < sample_count) ? available : sample_count;

    SPI.beginTransaction(SPISettings(10000000,MSBFIRST,SPI_MODE0));
    digitalWrite(CS_VIB_PIN,LOW);
    SPI.transfer(0xF8);

    uint16_t valid_count = 0;

    for (uint16_t i = 0; i < read_count; i++) {
        uint8_t tag = SPI.transfer(0x00);
        uint8_t xl  = SPI.transfer(0x00);
        uint8_t xh  = SPI.transfer(0x00);
        uint8_t yl  = SPI.transfer(0x00);
        uint8_t yh  = SPI.transfer(0x00);
        uint8_t zl  = SPI.transfer(0x00);
        uint8_t zh  = SPI.transfer(0x00);

        dbg_last_tag = tag;

        // IIS3DWB TAG 格式: bits[7:6]=传感器类型(00=XL), bits[5:0]=序列计数
        // 由于 IIS3DWB 只有加速度传感器，所有 TAG 的 bits[7:6] 应该是 00
        // 移除错误的校验 (tag & 0x60) == 0x20，接受所有有效 TAG
        // 如果 TAG 的高位不为 00，可能是通信错误，跳过该样本
        if ((tag & 0xC0) != 0x00) {
            dbg_tag_fail++;
            continue;
        }
        dbg_tag_pass++;

        if (axis_mode == 3) {
            out_buffer[valid_count*3 + 0] = (int16_t)(xh << 8 | xl);
            out_buffer[valid_count*3 + 1] = (int16_t)(yh << 8 | yl);
            out_buffer[valid_count*3 + 2] = (int16_t)(zh << 8 | zl);
        } else if (axis_mode == 1) {
            out_buffer[valid_count] = (int16_t)(zh << 8 | zl);
        }
        valid_count++;
    }
    digitalWrite(CS_VIB_PIN,HIGH);
    SPI.endTransaction();

    return valid_count;
}

void set_sensor_range(uint8_t range_index) {
    /*
     * IIS3DWB CTRL1_XL 寄存器的 FS_XL[1:0] 位于 bits[3:2]:
     *   00 = ±2g   → fs_bits = 0x00
     *   01 = ±16g  → fs_bits = 0x04 (bit2=1)
     *   10 = ±4g   → fs_bits = 0x08 (bit3=1)
     *   11 = ±8g   → fs_bits = 0x0C (bit3=1, bit2=1)
     *
     * 必须与 EdgeDSP::get_sensitivity() 的灵敏度表完全对应!
     *   case 0 → 灵敏度 0.000061f (±2g)
     *   case 1 → 灵敏度 0.000122f (±16g)
     *   case 2 → 灵敏度 0.000244f (±8g)
     *   case 3 → 灵敏度 0.000488f (±4g)
     */
    uint8_t fs_bits = 0x00;
    switch(range_index) {
        case 0: fs_bits = 0x00; break;  // ±2g
        case 1: fs_bits = 0x04; break;  // ±16g (FS_XL=01)
        case 2: fs_bits = 0x0C; break;  // ±8g  (FS_XL=11)
        case 3: fs_bits = 0x08; break;  // ±4g  (FS_XL=10)
    }
    uint8_t ctrl1_val = readRegister(0x10);
    ctrl1_val &= ~(0x0C);  // 清除 FS_XL bits
    ctrl1_val |= fs_bits;
    writeRegister(0x10, ctrl1_val);
    Serial.printf("[SENSOR] 硬件量程已物理切换! 当前挡位索引: %d\n", range_index);
}
