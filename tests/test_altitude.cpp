#include <cassert>
#include <cstdio>
#include <climits>
#include "decoder/altitude.h"

// altitude_decode_gillham takes the 12-bit ME altitude field (ME bits 9-20):
//   C1 A1 C2 A2 C4 A4 B1 Q B2 D2 B4 D4
// Expected values below match pyModeS (altcode / gray2alt) and dump1090
// (ModeAToModeC), which agree on all 4096 codes.

int main()
{
    // ── Q=1: 25 ft binary, alt = 25*N - 1000, N = field without the Q bit ──

    // pyModeS reference frame 8D40621D58C382D690C8AC2863A7: ME bytes C3 82
    // → field 0xC38 → FL380.
    assert(altitude_decode_gillham(0xC38) == 38000);

    // N=440: 888 = ((440 & 0x7F0) << 1) | Q | (440 & 0xF) → 10 000 ft
    assert(altitude_decode_gillham(888) == 10000);
    assert(altitude_decode_gillham(0x390) == 10200);

    // DF20 pyModeS frame A02014B400000000000000F9D514: 13-bit AC 0x14B4 with
    // the M bit removed → 0xA74 → 32 300 ft.
    assert(altitude_decode_gillham(0xA74) == 32300);

    // Bottom of the range: N=0 → -1000 ft; N=14 → -650 ft
    assert(altitude_decode_gillham(0x10) == -1000);
    assert(altitude_decode_gillham(0x1E) == -650);
    assert(altitude_decode_gillham(0x70) == 200);

    // All ones: N=2047 → 50 175 ft. Bits above the 12-bit field are ignored.
    assert(altitude_decode_gillham(0xFFF) == 50175);
    assert(altitude_decode_gillham(0x1FFF) == 50175);
    assert(altitude_decode_gillham(0xFF0) == 49800);

    // ── Q=0: Gillham Gray code, 100 ft steps ──
    assert(altitude_decode_gillham(0x080) == -1200); // C4
    assert(altitude_decode_gillham(0x200) == -1000); // C2
    assert(altitude_decode_gillham(0x20A) == 0);
    assert(altitude_decode_gillham(0xA0A) == 100);
    assert(altitude_decode_gillham(0x828) == 1200);
    assert(altitude_decode_gillham(0x220) == 2500);
    assert(altitude_decode_gillham(0x362) == 10000);
    assert(altitude_decode_gillham(0x603) == 31500);

    // Invalid Gillham codes: no C bits set (100 ft Gray = 0), or 100 ft Gray
    // decoding to 5/6 (C1+C4).
    assert(altitude_decode_gillham(0x000) == INT32_MIN);
    assert(altitude_decode_gillham(0x040) == INT32_MIN);
    assert(altitude_decode_gillham(0x007) == INT32_MIN);
    assert(altitude_decode_gillham(0x880) == INT32_MIN);

    printf("test_altitude: all tests passed\n");
    return 0;
}
