#ifndef EDGE_DSP_H
#define EDGE_DSP_H

#include <stdint.h>
#include <stddef.h>

class EdgeDSP {
public:
    static void compute_features(
        int16_t* raw_data,
        size_t length,
        float sensitivity,
        float& out_rms,
        float& out_peak,
        float& out_pk_pk,
        float& out_kurtosis
    );

    static float get_sensitivity(uint8_t range_index);
};

#endif
