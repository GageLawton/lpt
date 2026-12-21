// End-to-end: 2 MSPS uint8 I/Q capture → magnitude → preamble → demod →
// CRC / AP → decoders. tests/data/sample.cu8 is synthesized by
// tests/data/gen_sample_cu8.cpp from pyModeS reference frames (each sent three
// times at different signal levels, with noise, carrier phase/frequency offset
// and fractional timing offset), so every decoded value is known exactly.
//
// The scan loop below mirrors the per-chunk loop in src/main-web.cpp.
#undef NDEBUG // this test is only asserts: keep them in every build type
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "dsp/mag.h"
#include "dsp/preamble.h"
#include "dsp/demod.h"
#include "decoder/modes.h"
#include "decoder/altitude.h"
#include "decoder/cpr.h"
#include "decoder/callsign.h"
#include "decoder/velocity.h"
#include "decoder/surface.h"
#include "decoder/squawk.h"
#include "tracker/aircraft_table.h"

#ifndef LPT_TEST_DATA_DIR
#define LPT_TEST_DATA_DIR "tests/data"
#endif

static std::string to_hex(const uint8_t* b, int n)
{
    std::string s;
    char        tmp[3];
    for (int i = 0; i < n; i++) {
        snprintf(tmp, sizeof(tmp), "%02X", b[i]);
        s += tmp;
    }
    return s;
}

static bool approx(double a, double b, double tol)
{
    return fabs(a - b) < tol;
}

// CPR fields share one layout across airborne and surface position messages.
struct Cpr {
    uint32_t lat = 0, lon = 0;
    bool     seen = false;
};

struct Result {
    std::vector<std::string> frames; // hex of every accepted frame, in order
    Cpr                      even, odd; // airborne pair (only 40621D sends one)
    SurfacePos               surface {};
};

// Apply one CRC-valid DF17/18 frame to the aircraft table.
static void apply_me(const ModeSFrame& frame, Aircraft* ac, Result* out)
{
    const uint8_t* me = frame.data + 4;
    uint8_t        tc = modes_tc(&frame);
    if (tc >= 1 && tc <= 4) {
        assert(callsign_decode(me, ac->callsign));
    } else if (tc >= 5 && tc <= 8) {
        assert(surface_decode(me, 52.3167, 4.7333, &out->surface)); // Schiphol
    } else if (tc >= 9 && tc <= 18) {
        Cpr& c          = ((me[2] >> 2) & 1) ? out->odd : out->even;
        c.lat           = ((uint32_t)(me[2] & 0x03) << 15) | ((uint32_t)me[3] << 7) | (me[4] >> 1);
        c.lon           = ((uint32_t)(me[4] & 0x01) << 16) | ((uint32_t)me[5] << 8) | me[6];
        c.seen          = true;
        ac->altitude_ft = altitude_decode_gillham((uint16_t)((me[1] << 4) | (me[2] >> 4)));
    } else if (tc == 19) {
        assert(velocity_decode(me, &ac->groundspeed_kt, &ac->heading_deg, &ac->vert_rate_fpm));
    }
}

static void scan(const std::vector<uint8_t>& iq, Result* out)
{
    std::vector<float> mag(iq.size() / 2);
    iq_to_mag(iq.data(), (uint32_t)iq.size(), mag.data());
    uint32_t mag_len = (uint32_t)mag.size();
    uint32_t pos     = 0;

    while (pos + 16 + 56 * DEMOD_SAMPLES_PER_BIT <= mag_len) {
        int pre = preamble_search(mag.data() + pos, mag_len - pos);
        if (pre < 0) break;
        // A rejected frame resumes one sample after its preamble, not after the
        // 16 samples: a false hit in noise can overlap the real preamble.
        uint32_t retry = pos + (uint32_t)pre + 1;
        pos += (uint32_t)pre + 16;

        uint8_t raw[14] = {};
        uint8_t len     = demod_frame(mag.data() + pos, mag_len - pos, raw);
        if (len == 0) {
            pos = retry;
            continue;
        }

        uint8_t df = raw[0] >> 3;
        if (df == 5 || df == 21) {
            // AP parity can't be checked, so only known aircraft are believed.
            Aircraft* ac = table_lookup(modes_ap_icao(raw, len));
            if (!ac) {
                pos = retry;
                continue;
            }
            ac->squawk = decode_mode_a(modes_id_field(raw));
        } else {
            ModeSFrame frame {};
            if (!modes_parse(raw, len, &frame)) {
                pos = retry;
                continue;
            }
            if (frame.icao != 0) apply_me(frame, table_upsert(frame.icao, 1), out);
        }
        out->frames.push_back(to_hex(raw, len));
        pos += (uint32_t)len * 8 * DEMOD_SAMPLES_PER_BIT;
    }
}

int main()
{
    const char* path = LPT_TEST_DATA_DIR "/sample.cu8";
    FILE*       fp   = fopen(path, "rb");
    if (!fp) {
        perror(path);
        return 1;
    }
    std::vector<uint8_t> iq(1024 * 1024);
    iq.resize(fread(iq.data(), 1, iq.size(), fp));
    fclose(fp);
    // 2000 samples per reply slot (27 replies) plus a noise-only lead-in slot.
    // A different size usually means git rewrote line endings in the file.
    assert(iq.size() == 28 * 2000 * 2);

    Result r;
    scan(iq, &r);

    // Every frame decodes byte-for-byte once per pass and nothing else is
    // accepted. The DF5 from 510AF9, an aircraft with no track, is ignored.
    const char* const expected[] = {
        "8D4840D6202CC371C32CE0576098", "8D406B902015A678D4D220AA4BDA",
        "8D40621D58C382D690C8AC2863A7", "8D40621D58C386435CC412692AD6",
        "8D485020994409940838175B284F", "8DA05F219B06B6AF189400CBC33F",
        "8C4841753A9A153237AEF0F275BE", "2A00516D584364",
    };
    const size_t nexp = sizeof(expected) / sizeof(expected[0]);
    if (r.frames.size() != nexp * 3) {
        fprintf(stderr, "decoded %zu frames, expected %zu:\n", r.frames.size(), nexp * 3);
        for (const auto& f : r.frames) fprintf(stderr, "  %s\n", f.c_str());
    }
    assert(r.frames.size() == nexp * 3);
    for (size_t i = 0; i < r.frames.size(); i++) assert(r.frames[i] == expected[i % nexp]);

    // Exactly the six transmitting aircraft: no ICAO 000000 or noise ghosts
    int tracks = 0;
    table_for_each([](const Aircraft*, void* ctx) { ++*(int*)ctx; }, &tracks);
    assert(tracks == 6);
    assert(!table_lookup(0));
    assert(!table_lookup(0x510AF9));

    const Aircraft* klm = table_lookup(0x4840D6);
    const Aircraft* ezy = table_lookup(0x406B90);
    assert(klm && strcmp(klm->callsign, "KLM1023") == 0);
    assert(ezy && strcmp(ezy->callsign, "EZY85MH") == 0);

    // 40621D: squawk from the DF5; the last airborne message is the odd frame,
    // which also reports FL380. The even frame gives the pyModeS position.
    const Aircraft* pos = table_lookup(0x40621D);
    assert(pos && pos->altitude_ft == 38000);
    assert(pos->squawk == 356);
    double lat, lon;
    assert(r.even.seen && r.odd.seen);
    assert(cpr_decode_global(r.even.lat, r.even.lon, r.odd.lat, r.odd.lon, 0, &lat, &lon));
    assert(approx(lat, 52.257202, 0.000005));
    assert(approx(lon, 3.919373, 0.000005));

    const Aircraft* gs = table_lookup(0x485020);
    assert(gs && approx(gs->groundspeed_kt, 159.20, 0.01));
    assert(approx(gs->heading_deg, 182.88, 0.01));
    assert(gs->vert_rate_fpm == -832);

    const Aircraft* tas = table_lookup(0xA05F21);
    assert(tas && tas->groundspeed_kt == 375.0f);
    assert(approx(tas->heading_deg, 243.98, 0.01));
    assert(tas->vert_rate_fpm == -2304);

    assert(table_lookup(0x484175));
    assert(approx(r.surface.lat, 52.320561, 0.00001));
    assert(approx(r.surface.lon, 4.735735, 0.00001));
    assert(r.surface.heading_deg == 92.8125f);
    assert(r.surface.speed_kt == 17.0f);

    printf("test_iq_fixture: all tests passed (%zu frames)\n", r.frames.size());
    return 0;
}
