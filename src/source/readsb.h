#pragma once
#include <cstdint>
#include <string>
#include <vector>

// One aircraft from a readsb-format response: the "ac" array of
// /v2/point/{lat}/{lon}/{radius} (adsb.lol, airplanes.live, adsb.fi) or the
// "aircraft" array of a local readsb/tar1090 aircraft.json.
struct ReadsbAircraft {
    uint32_t icao        = 0;
    char     callsign[9] = {}; // trimmed, NUL-terminated; "" if absent

    bool   has_pos = false;
    double lat     = 0.0;
    double lon     = 0.0;

    bool    has_alt   = false;
    int32_t alt_ft    = 0; // barometric (falls back to geometric); 0 when on ground
    bool    on_ground = false; // alt_baro == "ground"

    bool  has_gs = false;
    float gs_kt  = 0.0f;

    bool  has_track = false;
    float track_deg = 0.0f; // track, else true_heading, else mag_heading

    bool    has_vrate = false;
    int32_t vrate_fpm = 0; // baro_rate, else geom_rate

    uint16_t squawk      = 0; // e.g. "7700" → 7700; 0 = absent
    uint8_t  emitter_cat = 0; // lpt encoding (TC << 3) | CA, as the decoder produces; 0 = unknown
    uint8_t  emergency   = 0; // TC28 code: 1 general 2 lifeguard 3 minfuel 4 nordo
                           //            5 unlawful 6 downed 7 reserved
    uint32_t messages = 0; // provider's message count; 0 = absent

    double seen_s     = 0.0; // seconds since any message
    double seen_pos_s = -1.0; // seconds since position; < 0 = absent (assume fresh)
};

struct ReadsbResponse {
    std::vector<ReadsbAircraft> aircraft;
    size_t skipped = 0; // entries without a usable 24-bit ICAO ("~" = non-ICAO)
    double now_s   = 0.0; // provider timestamp (Unix s), 0 if absent
};

// Parse a readsb JSON document. Returns false (with err set) if the body is
// not JSON or has no "ac"/"aircraft" array. Malformed individual entries are
// skipped and counted, not fatal.
bool readsb_parse(const std::string& body, ReadsbResponse& out, std::string* err = nullptr);

// Merge one record into the shared aircraft table (caller holds the table
// mutex). now_ms is the steady-clock time of the poll; seen/seen_pos are
// subtracted from it. Records older than timeout_ms are ignored so the
// normal expiry keeps working. A trail point is appended only when the
// position actually changed. Returns false if the record was ignored.
bool readsb_apply(const ReadsbAircraft& r, uint64_t now_ms, uint64_t timeout_ms);
