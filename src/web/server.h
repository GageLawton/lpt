#pragma once
#include <string>
#include <mutex>
#include <atomic>
#include <cstdint>

struct ServerConfig {
    int         port           = 8080;
    std::string web_dir        = "web";
    double      center_lat     = 0.0;
    double      center_lon     = 0.0;
    std::string receiver_label = "HOME";
    // Active data source, sent as stats.source: "rtlsdr" | "replay" | "net".
    std::string source = "rtlsdr";
    // false → DSP-only stats (crcFailLastSec, bufOverflows, bufFillPct) are sent as null.
    bool dsp_stats = true;
    // Internet provider display name (e.g. "adsb.lol"), sent as stats.provider; empty → null.
    std::string provider;
};

struct WebStats {
    std::atomic<uint64_t> msgs_total {0};
    std::atomic<uint32_t> msgs_last_sec {0};
    std::atomic<uint32_t> crc_fail_last_sec {0};
    std::atomic<uint32_t> buf_overflows {0}; // ring buffer overflow events
    std::atomic<uint32_t> buf_fill_pct {0}; // last-sampled ring buffer fill %
    std::atomic<uint64_t> start_ms {0};
    // Link to the data source: false while an internet feed is failing (sent as stats.linkUp).
    std::atomic<bool> link_up {true};
    // steady-clock ms of the last successful internet poll; 0 = never (stats.pollAgeMs).
    std::atomic<uint64_t> last_update_ms {0};
};

// Start the HTTP server — blocks until server_stop() is called.
// table_mutex guards the aircraft table in aircraft_table.cpp.
void server_run(const ServerConfig& cfg, std::mutex& table_mutex, WebStats& stats);

// Signal server_run() to return cleanly.
void server_stop();
