#pragma once
#include <cstdint>
#include "crc.h"

// Decode a 13-bit Mode A identity field → 4-digit squawk as a decimal number
// (e.g. 7700). Used by DF5/DF21 surveillance replies and TC28 ST1.
// Bit layout (MSB first, ID[12..0]): C1 A1 C2 A2 C4 A4 X B1 D1 B2 D2 B4 D4
// A digits: A4=bit7, A2=bit9, A1=bit11
// B digits: B4=bit1, B2=bit3, B1=bit5
// C digits: C4=bit8, C2=bit10, C1=bit12
// D digits: D4=bit0, D2=bit2, D1=bit4
inline uint16_t decode_mode_a(uint16_t id)
{
    uint8_t A = (((id >> 7) & 1) << 2) | (((id >> 9) & 1) << 1) | ((id >> 11) & 1);
    uint8_t B = (((id >> 1) & 1) << 2) | (((id >> 3) & 1) << 1) | ((id >> 5) & 1);
    uint8_t C = (((id >> 8) & 1) << 2) | (((id >> 10) & 1) << 1) | ((id >> 12) & 1);
    uint8_t D = (((id >> 0) & 1) << 2) | (((id >> 2) & 1) << 1) | ((id >> 4) & 1);
    return (uint16_t)(A * 1000 + B * 100 + C * 10 + D);
}

// Recover the ICAO address from an address/parity (AP) reply such as DF0/4/5/
// 16/20/21: AP = ICAO XOR CRC(payload), so ICAO = CRC(payload) XOR AP.
// len is the full frame length in bytes (7 or 14).
inline uint32_t modes_ap_icao(const uint8_t* raw, uint8_t len)
{
    uint32_t crc = modes_crc(raw, (uint8_t)(len - 3));
    uint32_t ap  = ((uint32_t)raw[len - 3] << 16) | ((uint32_t)raw[len - 2] << 8) | raw[len - 1];
    return (crc ^ ap) & 0xFFFFFF;
}

// 13-bit identity (squawk) field of a DF5/DF21 reply: bits 20-32.
inline uint16_t modes_id_field(const uint8_t* raw)
{
    return (uint16_t)(((raw[2] & 0x1F) << 8) | raw[3]);
}
