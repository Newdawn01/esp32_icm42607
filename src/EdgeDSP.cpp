#include "EdgeDSP.h"
#include <math.h>

float EdgeDSP::get_sensitivity(uint8_t range_index) {
    switch (range_index) {
        case 0: return 0.000061f;
        case 1: return 0.000122f;
        case 2: return 0.000244f;
        case 3: return 0.000488f;
        default: return 0.000488f;
    }
}

void EdgeDSP::compute_features(
    int16_t* raw_data,
    size_t length,
    float sensitivity,
    float& out_rms,
    float& out_peak,
    float& out_pk_pk,
    float& out_kurtosis
) {
    float sum = 0.0f;
    for (size_t i = 0; i < length; i++) {
        float g_val = (float)raw_data[i] * sensitivity;
        sum += g_val;
    }
    float mean = sum / (float)length;

    float sum_sq  = 0.0f;
    float sum_4th = 0.0f;
    float max_abs = 0.0f;
    float max_val = -1e30f;
    float min_val =  1e30f;

    for (size_t i = 0; i < length; i++) {
        float g_val = (float)raw_data[i] * sensitivity;
        float val = g_val - mean;

        float val_sq = val * val;
        sum_sq  += val_sq;
        sum_4th += val_sq * val_sq;

        float abs_val = fabsf(val);
        if (abs_val > max_abs) {
            max_abs = abs_val;
        }
        if (g_val > max_val) max_val = g_val;
        if (g_val < min_val) min_val = g_val;
    }

    float variance = sum_sq / (float)length;
    out_rms   = sqrtf(variance);
    out_peak  = max_abs;
    out_pk_pk = max_val - min_val;

    /*
     * ============================================================
     *  🚨 第一道防线：静音保护（RMS 门限）
     * ============================================================
     *
     *  当 RMS < 0.01g 时，说明机器基本没在振动，
     *  传感器只读到一点点底噪。这时算峭度没意义，
     *  直接赋值 3.0（高斯噪声理论值）。
     *
     *  之前门限设 0.005 太低了——传感器放桌上时
     *  RMS 大约 0.015~0.03，已经过了门限检查，
     *  但数据里混了 SPI 毛刺，峭度照样爆炸。
     *  现在提高到 0.01，覆盖更多"假信号"场景。
     */
    if (out_rms < 0.01f) {
        out_kurtosis = 3.0f;
        return;
    }

    /*
     * ============================================================
     *  🚨 第二道防线：波峰因子保护（Crest Factor Gate）
     * ============================================================
     *
     *  波峰因子 = Peak / RMS，也叫"峰值因数"。
     *
     *  正常振动的波峰因子一般在 1.4~6 之间。
     *  如果波峰因子异常高（比如 > 100），说明数据里有"超级尖峰"，
     *  可能是 SPI 通信毛刺！
     *
     *  但人为敲击/冲击信号确实会产生高波峰因子（10~50），
     *  所以阈值设为 100，只过滤极端异常数据。
     */
    float crest_factor = out_peak / out_rms;
    if (crest_factor > 100.0f) {
        out_kurtosis = 3.0f;
        return;
    }

    float m4 = sum_4th / (float)length;
    out_kurtosis = m4 / (variance * variance);
}
