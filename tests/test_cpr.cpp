#include <cstdio>
#include <cassert>
#include <cmath>
#include "decoder/cpr.h"

static bool approx(double a, double b, double tol = 0.01)
{
    return fabs(a - b) < tol;
}

int main()
{
    // Well-known airborne CPR pair (8D40621D58C382D690C8AC2863A7 /
    // 8D40621D58C386435CC412692AD6): even-last decodes to 52.2572, 3.9194;
    // odd-last decodes to 52.2658, 3.9389.
    uint32_t lat_e = 93000, lon_e = 51372;
    uint32_t lat_o = 74158, lon_o = 50194;

    double lat, lon;

    // Global decode (last frame was even, so last_odd=0)
    bool ok = cpr_decode_global(lat_e, lon_e, lat_o, lon_o, 0, &lat, &lon);
    assert(ok);
    assert(approx(lat, 52.2572, 0.001));
    assert(approx(lon, 3.9194, 0.001));

    // Local decode using even frame with reference close to the expected position
    double lat2, lon2;
    ok = cpr_decode_local(lat_e, lon_e, 0, 52.0, 3.5, &lat2, &lon2);
    assert(ok);
    assert(approx(lat2, lat, 0.001));
    assert(approx(lon2, lon, 0.001));

    // Global decode with odd frame received last
    {
        double lat_g, lon_g;
        bool   g = cpr_decode_global(lat_e, lon_e, lat_o, lon_o, 1, &lat_g, &lon_g);
        assert(g);
        assert(approx(lat_g, 52.2658, 0.001));
        assert(approx(lon_g, 3.9389, 0.001));
    }

    // Local decode using odd frame with a nearby reference
    {
        double lat_l, lon_l;
        bool   g = cpr_decode_local(lat_o, lon_o, 1, 52.0, 3.5, &lat_l, &lon_l);
        assert(g);
        assert(approx(lat_l, 52.2658, 0.001));
        assert(approx(lon_l, 3.9389, 0.001));
    }

    // Local decode with a reference far from the aircraft (Sydney while the
    // frames are over the Netherlands). Local CPR is only unambiguous within
    // half a zone of the reference, so it resolves to the aliased position
    // near Sydney: within half a lat zone (3 deg) and the 5 deg plausibility
    // gate of the reference, and nowhere near the true position.
    {
        double lat_far = 0, lon_far = 0;
        bool   g = cpr_decode_local(lat_e, lon_e, 0, -33.8, 151.2, &lat_far, &lon_far);
        assert(g);
        assert(fabs(lat_far - -33.8) <= 3.0);
        assert(fabs(lon_far - 151.2) <= 5.0);
        assert(!approx(lat_far, 52.2572, 1.0));
    }

    printf("test_cpr: all tests passed\n");
    return 0;
}
