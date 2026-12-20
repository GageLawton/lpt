// Surface position (TC 5-8): CPR with 90° zones, ground track and movement.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdint>

#include "decoder/modes.h"
#include "decoder/cpr.h"
#include "decoder/surface.h"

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

static bool approx(double a, double b, double tol)
{
    return fabs(a - b) < tol;
}

int main()
{
    // pyModeS reference: 8C4841753A9A153237AEF0F275BE, receiver at Amsterdam
    // Schiphol (52.3167, 4.7333) → 52.320561 N, 4.735735 E (pyModeS
    // surface_position_with_ref algorithm), track 92.8125°,
    // 17 kt (MOV 41).
    {
        uint8_t raw[14];
        assert(hex2bytes("8C4841753A9A153237AEF0F275BE", raw) == 14);

        ModeSFrame frame {};
        assert(modes_parse(raw, 14, &frame));
        assert(frame.icao == 0x484175);
        assert(modes_tc(&frame) == 7);

        SurfacePos pos {};
        assert(surface_decode(frame.data + 4, 52.3167, 4.7333, &pos));
        assert(approx(pos.lat, 52.320561, 0.00001));
        assert(approx(pos.lon, 4.735735, 0.00001));
        assert(pos.heading_deg == 92.8125f);
        assert(pos.speed_kt == 17.0f);
    }

    // Same frame, reference a few km away in each direction: still resolves
    // to the same spot (the 90° zone ambiguity is resolved by the reference).
    {
        uint8_t raw[14];
        hex2bytes("8C4841753A9A153237AEF0F275BE", raw);
        const double refs[][2] = {{52.40, 4.60}, {52.25, 4.85}, {52.0, 5.5}};
        for (const auto& r : refs) {
            SurfacePos pos {};
            assert(surface_decode(raw + 4, r[0], r[1], &pos));
            assert(approx(pos.lat, 52.320561, 0.00001));
            assert(approx(pos.lon, 4.735735, 0.00001));
        }
    }

    // Surface CPR directly: odd frame, lat/lon fields from the reference frame
    // (lat_cpr 39195, lon_cpr 110320). With the old 360° longitude zones this
    // landed ~4° east (8.657 E).
    {
        double lat, lon;
        assert(cpr_decode_local(39195, 110320, 1, 52.3167, 4.7333, &lat, &lon, true));
        assert(approx(lat, 52.320561, 0.00001));
        assert(approx(lon, 4.735735, 0.00001));
    }

    // Track status bit clear → heading reported as -1 (unknown)
    {
        uint8_t raw[14];
        hex2bytes("8C4841753A9A153237AEF0F275BE", raw);
        uint8_t me[7];
        for (int i = 0; i < 7; i++) me[i] = raw[4 + i];
        me[1] &= (uint8_t)~0x08; // clear S (ME bit 13)
        SurfacePos pos {};
        assert(surface_decode(me, 52.3167, 4.7333, &pos));
        assert(pos.heading_deg == -1.0f);
    }

    // Track bits: TRK = 127 → 357.1875°, TRK = 64 → 180°. TRK is ME bits
    // 14-20: low 3 bits of me[1] and high 4 bits of me[2].
    {
        uint8_t raw[14];
        hex2bytes("8C4841753A9A153237AEF0F275BE", raw);
        uint8_t me[7];
        for (int i = 0; i < 7; i++) me[i] = raw[4 + i];

        me[1] = (uint8_t)((me[1] & 0xF8) | 0x07);
        me[2] = (uint8_t)((me[2] & 0x0F) | 0xF0);
        SurfacePos pos {};
        assert(surface_decode(me, 52.3167, 4.7333, &pos));
        assert(pos.heading_deg == 357.1875f);

        me[1] = (uint8_t)((me[1] & 0xF8) | 0x04);
        me[2] = (uint8_t)(me[2] & 0x0F);
        assert(surface_decode(me, 52.3167, 4.7333, &pos));
        assert(pos.heading_deg == 180.0f);
        // Changing TRK must not disturb the CPR fields
        assert(approx(pos.lat, 52.320561, 0.00001));
        assert(approx(pos.lon, 4.735735, 0.00001));
    }

    printf("test_surface: all tests passed\n");
    return 0;
}
