#pragma once
#include "source.h"
#include "radio/ring_buffer.h"

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>

// The DSP/decode loop: drains raw 8-bit IQ from ring, decodes Mode S frames
// into the aircraft table, updates WebStats and expires aircraft. Returns when
// running becomes false. Implemented by the binary (see main-web.cpp).
using DspLoopFn = void (*)(RingBuffer& ring, const std::atomic<bool>& running, SourceContext& ctx);

// Base for sources that produce raw IQ samples: a feeder thread pushes into a
// ring buffer, and a DSP thread runs DspLoopFn over it.
class IqSource : public Source
{
public:
    explicit IqSource(DspLoopFn dsp);
    ~IqSource() override;

    bool        start(SourceContext& ctx) override;
    void        stop() override;
    SourceStats stats() const override
    {
        return {true};
    }

protected:
    // Open the input (device or file). Called from start(), before any thread.
    virtual bool open() = 0;
    // Feeder thread body: push samples with push() until running() is false.
    virtual void feed() = 0;
    // Ask a blocking feed() to return (e.g. cancel async USB reads).
    virtual void interrupt() { }
    // Release the input. Called after the feeder thread has been joined.
    virtual void close() { }

    bool running() const
    {
        return m_running.load();
    }
    void push(const uint8_t* buf, uint32_t len);

private:
    DspLoopFn                   m_dsp;
    std::unique_ptr<RingBuffer> m_ring;
    std::atomic<bool>           m_running {false};
    std::thread                 m_feed_thread;
    std::thread                 m_dsp_thread;
    SourceContext*              m_ctx = nullptr;
};

// Replays a raw 8-bit IQ capture file in a loop.
class ReplaySource : public IqSource
{
public:
    ReplaySource(DspLoopFn dsp, std::string path);
    const char* name() const override
    {
        return "replay";
    }

protected:
    bool open() override;
    void feed() override;
    void close() override;

private:
    std::string m_path;
    FILE*       m_file = nullptr;
};

#ifdef LPT_WITH_RTLSDR
// Live samples from an RTL-SDR dongle at 1090 MHz, 2 MSPS.
class RtlSdrSource : public IqSource
{
public:
    RtlSdrSource(DspLoopFn dsp, int gain_tenth_db);
    const char* name() const override
    {
        return "rtlsdr";
    }

protected:
    bool open() override;
    void feed() override;
    void interrupt() override;
    void close() override;

private:
    int m_gain_tenth_db;
};
#endif
