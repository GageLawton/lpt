#include <cstdio>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>
#include "dsp/demod.h"
#include "dsp/preamble.h"
#include "decoder/crc.h"

// At 2 MSPS a Mode S bit is 1 µs = 2 samples. PPM: a 1 bit has its pulse in
// the first sample, a 0 bit in the second.
static const float HI = 1.0f;
static const float LO = 0.2f;

static void put_bit(float* mag, int i, uint8_t bit)
{
    mag[i * 2 + 0] = bit ? HI : LO;
    mag[i * 2 + 1] = bit ? LO : HI;
}

static int hex2bytes(const char* hex, uint8_t* out)
{
    int n = 0;
    while (hex[0] && hex[1]) {
        unsigned v = 0;
        sscanf(hex, "%02x", &v);
        out[n++] = (uint8_t)v;
        hex += 2;
    }
    return n;
}

// Magnitude buffer: `lead` noise samples, 16-sample preamble (pulses at 0, 2,
// 7, 9), then the frame's bits at 2 samples/bit, then `tail` noise samples.
static std::vector<float> synth_frame(const uint8_t* bytes, int nbytes, int lead, int tail)
{
    std::vector<float> mag(lead + 16 + nbytes * 8 * 2 + tail, 0.05f);
    float*             p = mag.data() + lead;
    for (int i = 0; i < 16; i++) p[i] = 0.05f;
    p[0] = p[2] = p[7] = p[9] = HI;
    p += 16;
    for (int i = 0; i < nbytes * 8; i++) put_bit(p, i, (bytes[i / 8] >> (7 - i % 8)) & 1);
    return mag;
}

int main()
{
    // Bits 1 0 1 1 0 at 2 samples/bit
    {
        const int     BITS          = 5;
        float         mag[BITS * 2] = {};
        const uint8_t pattern[BITS] = {1, 0, 1, 1, 0};
        for (int i = 0; i < BITS; i++) put_bit(mag, i, pattern[i]);

        uint8_t dst[112] = {};
        int     n        = demod_ook(mag, BITS * 2, dst);
        assert(n == BITS);
        for (int i = 0; i < BITS; i++) assert(dst[i] == pattern[i]);
    }

    // Input shorter than one bit period (< 2 samples) → 0 bits
    {
        float   tiny[1]  = {1.0f};
        uint8_t out[112] = {};
        assert(demod_ook(tiny, 1, out) == 0);
    }

    // Exactly 56 bits (short Mode S frame) from 112 samples
    {
        float   mag56[56 * 2];
        uint8_t expected[56];
        for (int i = 0; i < 56; i++) {
            expected[i] = i % 2;
            put_bit(mag56, i, expected[i]);
        }
        uint8_t out[112] = {};
        assert(demod_ook(mag56, 56 * 2, out) == 56);
        for (int i = 0; i < 56; i++) assert(out[i] == expected[i]);
    }

    // 112 bits from 224 samples; extra samples beyond 112 bits are ignored
    {
        float   mag112[112 * 2 + 20];
        uint8_t expected[112];
        for (int i = 0; i < 112; i++) {
            expected[i] = (i / 8) % 2;
            put_bit(mag112, i, expected[i]);
        }
        for (int i = 224; i < 244; i++) mag112[i] = HI;
        uint8_t out[112] = {};
        assert(demod_ook(mag112, 112 * 2 + 20, out) == 112);
        for (int i = 0; i < 112; i++) assert(out[i] == expected[i]);
    }

    // demod_frame: DF17 (long) reference frame, preamble located by the real
    // preamble detector on a 2 MSPS waveform, decodes byte-for-byte with valid CRC.
    {
        uint8_t ref[14];
        assert(hex2bytes("8D40621D58C382D690C8AC2863A7", ref) == 14);
        std::vector<float> mag = synth_frame(ref, 14, 37, 50);

        int pre = preamble_search(mag.data(), (uint32_t)mag.size());
        assert(pre == 37);
        uint8_t out[14] = {};
        uint8_t len     = demod_frame(mag.data() + pre + 16, (uint32_t)mag.size() - pre - 16, out);
        assert(len == 14);
        assert(memcmp(out, ref, 14) == 0);
        assert(modes_crc_valid(out, 14));
    }

    // demod_frame: DF5 (short) reply followed by plenty of samples → length is
    // chosen from DF (56 bits), not from the 112+ bits worth of samples left.
    {
        uint8_t ref[7];
        assert(hex2bytes("2A00516D492B80", ref) == 7);
        std::vector<float> mag = synth_frame(ref, 7, 0, 400);
        uint8_t            out[14];
        memset(out, 0xEE, sizeof(out));
        uint8_t len = demod_frame(mag.data() + 16, (uint32_t)mag.size() - 16, out);
        assert(len == 7);
        assert(memcmp(out, ref, 7) == 0);
    }

    // demod_frame: DF boundaries — DF15 is short, DF16 is long
    {
        uint8_t            df15[14] = {15 << 3};
        uint8_t            df16[14] = {16 << 3};
        uint8_t            out[14];
        std::vector<float> m15 = synth_frame(df15, 14, 0, 0);
        std::vector<float> m16 = synth_frame(df16, 14, 0, 0);
        assert(demod_frame(m15.data() + 16, (uint32_t)m15.size() - 16, out) == 7);
        assert(demod_frame(m16.data() + 16, (uint32_t)m16.size() - 16, out) == 14);
    }

    // demod_frame: long DF but only 56 bits of samples left → 0 (not truncated)
    {
        uint8_t ref[14];
        hex2bytes("8D40621D58C382D690C8AC2863A7", ref);
        std::vector<float> mag = synth_frame(ref, 14, 0, 0);
        uint8_t            out[14];
        assert(demod_frame(mag.data() + 16, 56 * 2, out) == 0);
        assert(demod_frame(mag.data() + 16, 112 * 2 - 1, out) == 0);
        assert(demod_frame(mag.data() + 16, 112 * 2, out) == 14);
        assert(demod_frame(mag.data() + 16, 4, out) == 0); // < 5 DF bits
    }

    printf("test_demod: all tests passed\n");
    return 0;
}
