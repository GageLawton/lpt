#include "demod.h"

// At 2 MSPS each Mode S bit is 1 µs = 2 samples; compare first half vs second half.
int demod_ook(const float* mag, uint32_t len, uint8_t* dst)
{
    int      bits = 0;
    uint32_t n    = len / DEMOD_SAMPLES_PER_BIT;
    if (n > 112) n = 112;

    for (uint32_t i = 0; i < n; i++) {
        const float* b = mag + i * DEMOD_SAMPLES_PER_BIT;
        dst[bits++]    = (b[0] > b[1]) ? 1 : 0;
    }
    return bits;
}

uint8_t demod_frame(const float* mag, uint32_t len, uint8_t* bytes_out)
{
    // Need at least the 5 DF bits to know how long the frame is.
    uint8_t bits[112];
    int     nbits = demod_ook(mag, len, bits);
    if (nbits < 5) return 0;

    uint8_t df
        = (uint8_t)((bits[0] << 4) | (bits[1] << 3) | (bits[2] << 2) | (bits[3] << 1) | bits[4]);
    int nbits_needed = (df >= 16) ? 112 : 56;
    if (nbits < nbits_needed) return 0;

    uint8_t frame_len = (uint8_t)(nbits_needed / 8);
    for (int i = 0; i < frame_len; i++) {
        uint8_t byte = 0;
        for (int b = 0; b < 8; b++) byte = (uint8_t)((byte << 1) | bits[i * 8 + b]);
        bytes_out[i] = byte;
    }
    return frame_len;
}
