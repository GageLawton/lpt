#pragma once
#include <cstdint>
#include "../types.h"

// Mode S PPM at 2 MSPS: each bit is 1 µs = 2 samples. A 1 bit has its pulse in
// the first half-bit, a 0 bit in the second half-bit. The 8 µs preamble is 16
// samples, so data starts 16 samples after the preamble start.
static const uint32_t DEMOD_SAMPLES_PER_BIT = 2;

// Demodulate up to 112 PPM bits from magnitude samples that start at the first
// data bit (i.e. just after the 16-sample preamble). dst must hold 112 bytes,
// one bit (0/1) per byte. Returns the number of bits decoded.
int demod_ook(const float* mag, uint32_t len, uint8_t* dst);

// Demodulate one Mode S frame starting at the first data bit. The frame length
// comes from the downlink format in the first 5 bits, never from how many
// samples happen to be left: DF >= 16 is a 112-bit (14-byte) reply, anything
// else is 56-bit (7-byte). Bits are packed MSB-first into bytes_out, which must
// hold 14 bytes. Returns the frame length in bytes (7 or 14), or 0 when the
// buffer is too short to hold the whole frame.
uint8_t demod_frame(const float* mag, uint32_t len, uint8_t* bytes_out);
