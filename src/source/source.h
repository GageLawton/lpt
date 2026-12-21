#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>

struct WebStats;

// Everything a data source needs to feed the shared aircraft table.
// The table itself is the global one in tracker/aircraft_table.cpp; every
// table_* call must hold table_mutex.
struct SourceContext {
    std::mutex& table_mutex;
    WebStats&   stats;
    double      center_lat; // receiver / query centre
    double      center_lon;
    uint32_t    timeout_ms; // aircraft expiry window
};

// What a source reports beyond the shared message counters in WebStats.
struct SourceStats {
    bool dsp; // true: CRC-fail / buffer-fill counters in WebStats are meaningful
};

// A source of aircraft state: RTL-SDR, IQ replay, or an internet feed.
// Exactly one source runs at a time and writes into the shared table.
class Source
{
public:
    virtual ~Source() = default;

    // Open the input and start worker threads. On failure, prints a message
    // to stderr and returns false; no threads are left running.
    virtual bool start(SourceContext& ctx) = 0;

    // Stop and join all worker threads and release the input. Idempotent.
    virtual void stop() = 0;

    // Short machine name, sent to the browser as stats.source:
    // "rtlsdr" | "replay" | "net".
    virtual const char* name() const = 0;

    virtual SourceStats stats() const = 0;
};
