// Generates tests/data/sample.cu8: a synthesized 2 MSPS RTL-SDR capture
// (interleaved uint8 I/Q, 127.5 = zero) carrying known Mode S frames.
//
// No dongle was available to record a real capture, so this builds one the
// way the RF front end would see it: Gaussian receiver noise, then each reply
// as a 1090 MHz pulse train (8 µs preamble + PPM data, 0.5 µs chips = 1
// sample each at 2 MSPS) with its own amplitude, carrier phase, a small
// carrier frequency offset and a fractional sample-timing offset.
//
// The frames are pyModeS reference messages, so the decoded values are known:
//   8D4840D6202CC371C32CE0576098  DF17 4840D6 ident   KLM1023
//   8D406B902015A678D4D220AA4BDA  DF17 406B90 ident   EZY85MH
//   8D40621D58C382D690C8AC2863A7  DF17 40621D pos even, 38 000 ft
//   8D40621D58C386435CC412692AD6  DF17 40621D pos odd  → 52.257202 N 3.919373 E
//   8D485020994409940838175B284F  DF17 485020 velocity 159 kt 182.88° -832 fpm
//   8DA05F219B06B6AF189400CBC33F  DF17 A05F21 velocity 375 kt 243.98° -2304 fpm
//   8C4841753A9A153237AEF0F275BE  DF17 484175 surface (Schiphol)
//   2A00516D492B80                DF5  510AF9 squawk 0356 (56-bit reply from an
//                                      aircraft with no DF17: must be ignored)
// plus one synthesized reply, the same DF5 payload with the parity recomputed
// for an aircraft that does have a track:
//   2A00516D584364                DF5  40621D squawk 0356
// The whole list is sent three times at different signal levels.
//
// Build and run from the repo root (output is deterministic):
//   c++ -std=c++17 -O2 tests/data/gen_sample_cu8.cpp -o gen_sample_cu8
//   ./gen_sample_cu8 tests/data/sample.cu8
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

static const char* const kFrames[] = {
    "8D4840D6202CC371C32CE0576098",
    "8D406B902015A678D4D220AA4BDA",
    "8D40621D58C382D690C8AC2863A7",
    "8D40621D58C386435CC412692AD6",
    "8D485020994409940838175B284F",
    "8DA05F219B06B6AF189400CBC33F",
    "8C4841753A9A153237AEF0F275BE",
    "2A00516D492B80",
    "2A00516D584364",
};

static const double kPi         = 3.14159265358979323846;
static const int    kSampleRate = 2000000;
static const int    kGap        = 2000; // samples between replies (1 ms)
static const int    kPasses     = 3;

// Small deterministic PRNG (xorshift64*) so the file is reproducible.
static uint64_t g_rng = 0x9E3779B97F4A7C15ULL;
static double   uniform()
{
    g_rng ^= g_rng >> 12;
    g_rng ^= g_rng << 25;
    g_rng ^= g_rng >> 27;
    return (double)((g_rng * 0x2545F4914F6CDD1DULL) >> 11) / 9007199254740992.0;
}
static double gaussian()
{
    double u1 = uniform(), u2 = uniform();
    if (u1 < 1e-12) u1 = 1e-12;
    return sqrt(-2.0 * log(u1)) * cos(2.0 * kPi * u2);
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

// Chip sequence (one entry per 0.5 µs = per sample) for preamble + frame.
static std::vector<float> chips_for(const uint8_t* bytes, int nbytes)
{
    std::vector<float> c(16 + nbytes * 16, 0.0f);
    c[0] = c[2] = c[7] = c[9] = 1.0f;
    for (int i = 0; i < nbytes * 8; i++) {
        int bit           = (bytes[i / 8] >> (7 - i % 8)) & 1;
        c[16 + i * 2 + 0] = bit ? 1.0f : 0.0f;
        c[16 + i * 2 + 1] = bit ? 0.0f : 1.0f;
    }
    return c;
}

int main(int argc, char** argv)
{
    const char* out_path = argc > 1 ? argv[1] : "sample.cu8";
    const int   nframes  = (int)(sizeof(kFrames) / sizeof(kFrames[0]));

    const double noise_sigma        = 2.5; // uint8 counts, per I and Q
    const double amplitude[kPasses] = {60.0, 30.0, 90.0};
    const double timing[kPasses]    = {0.0, 0.25, 0.1}; // fractional sample offset

    size_t              nsamples = (size_t)(kGap + nframes * kPasses * kGap);
    std::vector<double> I(nsamples), Q(nsamples);
    for (size_t k = 0; k < nsamples; k++) {
        I[k] = noise_sigma * gaussian();
        Q[k] = noise_sigma * gaussian();
    }

    size_t at = kGap;
    for (int pass = 0; pass < kPasses; pass++) {
        for (int f = 0; f < nframes; f++) {
            uint8_t            bytes[14];
            int                n = hex2bytes(kFrames[f], bytes);
            std::vector<float> c = chips_for(bytes, n);

            double amp    = amplitude[pass] * (0.9 + 0.2 * uniform());
            double phase  = 2.0 * kPi * uniform();
            double f_off  = (uniform() - 0.5) * 100e3; // ±50 kHz carrier offset
            double dphase = 2.0 * kPi * f_off / kSampleRate;
            double tau    = timing[pass];

            // Envelope at sample k mixes the current and previous chip by the
            // timing offset, as a sampler not aligned to chip edges would see.
            for (size_t k = 0; k <= c.size(); k++) {
                double cur = k < c.size() ? c[k] : 0.0;
                double prv = k > 0 ? c[k - 1] : 0.0;
                double env = (1.0 - tau) * cur + tau * prv;
                double ph  = phase + dphase * (double)k;
                I[at + k] += amp * env * cos(ph);
                Q[at + k] += amp * env * sin(ph);
            }
            at += kGap;
        }
    }

    std::vector<uint8_t> iq(nsamples * 2);
    for (size_t k = 0; k < nsamples; k++) {
        double i      = std::round(127.5 + I[k]);
        double q      = std::round(127.5 + Q[k]);
        iq[2 * k]     = (uint8_t)(i < 0 ? 0 : i > 255 ? 255 : i);
        iq[2 * k + 1] = (uint8_t)(q < 0 ? 0 : q > 255 ? 255 : q);
    }

    FILE* fp = fopen(out_path, "wb");
    if (!fp) {
        perror(out_path);
        return 1;
    }
    size_t wrote = fwrite(iq.data(), 1, iq.size(), fp);
    fclose(fp);
    if (wrote != iq.size()) return 1;
    printf("wrote %zu bytes (%zu samples, %d replies) to %s\n", iq.size(), nsamples,
           nframes * kPasses, out_path);
    return 0;
}
