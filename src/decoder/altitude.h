#pragma once
#include <cstdint>

// Decode the 12-bit altitude field of an airborne-position ME (TC 9-18, ME
// bits 9-20; the AC field without its M bit). Layout, MSB first:
//   C1 A1 C2 A2 C4 A4 B1 Q B2 D2 B4 D4
// Q=1: 11-bit binary altitude in 25 ft steps from -1000 ft.
// Q=0: Gillham (Gray) coded altitude in 100 ft steps.
// Returns altitude in feet, or INT32_MIN when the field is not a valid code.
int32_t altitude_decode_gillham(uint16_t raw);
