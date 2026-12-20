// DF5 / DF21 surveillance replies: squawk (Mode A identity) and ICAO recovered
// from address/parity, plus the TC28 / DF5 identity-code decoder.
#include <cassert>
#include <cstdio>
#include <cstdint>
#include "decoder/squawk.h"
#include "decoder/crc.h"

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

int main()
{
    // pyModeS reference DF5 frame: identity code 0356
    {
        uint8_t raw[7];
        assert(hex2bytes("2A00516D492B80", raw) == 7);
        assert(((raw[0] >> 3) & 0x1F) == 5);
        assert(decode_mode_a(modes_id_field(raw)) == 356);
    }

    // Synthesized DF5 from ICAO 40621D squawking 7700: the address recovered
    // from AP must be that ICAO, and the squawk must be 7700.
    {
        const uint32_t icao   = 0x40621D;
        const uint16_t id7700 = (1 << 11) | (1 << 9) | (1 << 7) // A1 A2 A4 → A=7
            | (1 << 5) | (1 << 3) | (1 << 1); // B1 B2 B4 → B=7
        uint8_t  raw[7] = {5 << 3, 0x00, (uint8_t)(id7700 >> 8), (uint8_t)(id7700 & 0xFF)};
        uint32_t ap     = modes_crc(raw, 4) ^ icao;
        raw[4]          = (ap >> 16) & 0xFF;
        raw[5]          = (ap >> 8) & 0xFF;
        raw[6]          = ap & 0xFF;

        assert(modes_ap_icao(raw, 7) == icao);
        assert(decode_mode_a(modes_id_field(raw)) == 7700);

        // A single flipped payload bit changes the recovered address, so the
        // squawk would not attach to 40621D (DF5 only updates known tracks).
        raw[3] ^= 0x01;
        assert(modes_ap_icao(raw, 7) != icao);
    }

    // Synthesized DF21 (112-bit) from ICAO 3C6586 squawking 1200: the AP is
    // the last 3 of 14 bytes, so the 7-byte layout must not be used.
    {
        const uint32_t icao   = 0x3C6586;
        const uint16_t id1200 = (1 << 11) // A1 → A=1
            | (1 << 3); // B2 → B=2
        uint8_t  raw[14] = {21 << 3,
                            0x00,
                            (uint8_t)(id1200 >> 8),
                            (uint8_t)(id1200 & 0xFF),
                            0x10,
                            0x20,
                            0x30,
                            0x40,
                            0x50,
                            0x60,
                            0x70};
        uint32_t ap      = modes_crc(raw, 11) ^ icao;
        raw[11]          = (ap >> 16) & 0xFF;
        raw[12]          = (ap >> 8) & 0xFF;
        raw[13]          = ap & 0xFF;

        assert(modes_ap_icao(raw, 14) == icao);
        assert(decode_mode_a(modes_id_field(raw)) == 1200);
        assert(modes_ap_icao(raw, 7) != icao);
    }

    // Identity code digits: every digit position decodes independently
    assert(decode_mode_a(0) == 0);
    assert(decode_mode_a((1 << 4)) == 1); // D1 → D=1
    assert(decode_mode_a((1 << 12)) == 10); // C1 → C=1
    assert(decode_mode_a((1 << 0)) == 4); // D4 → D=4
    assert(decode_mode_a((1 << 6)) == 0); // X bit carries no digit

    printf("test_squawk: all tests passed\n");
    return 0;
}
