#include "altitude.h"
#include <cstdint>
#include <climits>

// Gray-code (reflected binary) to binary
static uint32_t gray_to_bin(uint32_t g)
{
    uint32_t b = 0;
    for (; g; g >>= 1) b ^= g;
    return b;
}

int32_t altitude_decode_gillham(uint16_t raw)
{
    raw &= 0xFFF;

    // 12-bit layout (bit 11 .. bit 0): C1 A1 C2 A2 C4 A4 B1 Q B2 D2 B4 D4
    if (raw & 0x10) {
        // Q=1: drop the Q bit (bit 4); the remaining 11 bits are N, alt = 25N - 1000.
        int32_t n = (int32_t)(((raw & 0xFE0) >> 1) | (raw & 0x0F));
        return n * 25 - 1000;
    }

    int C1 = (raw >> 11) & 1;
    int A1 = (raw >> 10) & 1;
    int C2 = (raw >> 9) & 1;
    int A2 = (raw >> 8) & 1;
    int C4 = (raw >> 7) & 1;
    int A4 = (raw >> 6) & 1;
    int B1 = (raw >> 5) & 1;
    int B2 = (raw >> 3) & 1;
    int D2 = (raw >> 2) & 1;
    int B4 = (raw >> 1) & 1;
    int D4 = (raw >> 0) & 1;

    // Gillham: the 500 ft increments are a Gray code over D2 D4 A1 A2 A4 B1 B2 B4
    // (D1 is never used for altitude); the 100 ft increments are a Gray code
    // over C1 C2 C4 that runs 1..5 and is reflected on odd 500 ft steps.
    uint32_t gray500 = (uint32_t)((D2 << 7) | (D4 << 6) | (A1 << 5) | (A2 << 4) | (A4 << 3)
                                  | (B1 << 2) | (B2 << 1) | B4);
    uint32_t gray100 = (uint32_t)((C1 << 2) | (C2 << 1) | C4);

    int32_t n500 = (int32_t)gray_to_bin(gray500);
    int32_t n100 = (int32_t)gray_to_bin(gray100);

    if (n100 == 0 || n100 == 5 || n100 == 6) return INT32_MIN;
    if (n100 == 7) n100 = 5;
    if (n500 & 1) n100 = 6 - n100;

    return n500 * 500 + n100 * 100 - 1300;
}
