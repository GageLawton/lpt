#include "iq_source.h"
#include "web/server.h"

#include <chrono>
#include <cstdio>
#include <utility>
#include <vector>

#ifdef LPT_WITH_RTLSDR
#include "radio/rtlsdr.h"
#endif

// ── IqSource ──────────────────────────────────────────────────────────────────

IqSource::IqSource(DspLoopFn dsp)
    : m_dsp(dsp)
    , m_ring(new RingBuffer)
{
    rb_init(m_ring.get());
}

IqSource::~IqSource()
{
    stop();
}

void IqSource::push(const uint8_t* buf, uint32_t len)
{
    if (!rb_push(m_ring.get(), buf, len) && m_ctx)
        m_ctx->stats.buf_overflows.fetch_add(1, std::memory_order_relaxed);
}

bool IqSource::start(SourceContext& ctx)
{
    if (m_running) return true;
    m_ctx = &ctx;
    if (!open()) return false;
    m_running     = true;
    m_dsp_thread  = std::thread([this]() { m_dsp(*m_ring, m_running, *m_ctx); });
    m_feed_thread = std::thread([this]() { feed(); });
    return true;
}

void IqSource::stop()
{
    if (!m_running.exchange(false)) return;
    interrupt(); // unblock feed() → join → close the input
    if (m_feed_thread.joinable()) m_feed_thread.join();
    close();
    if (m_dsp_thread.joinable()) m_dsp_thread.join();
}

// ── ReplaySource ──────────────────────────────────────────────────────────────

ReplaySource::ReplaySource(DspLoopFn dsp, std::string path)
    : IqSource(dsp)
    , m_path(std::move(path))
{
}

bool ReplaySource::open()
{
    m_file = fopen(m_path.c_str(), "rb");
    if (!m_file) {
        perror(("replay: " + m_path).c_str());
        return false;
    }
    return true;
}

void ReplaySource::feed()
{
    std::vector<uint8_t> buf(262144);
    while (running()) {
        size_t n = fread(buf.data(), 1, buf.size(), m_file);
        if (n == 0) {
            rewind(m_file);
            continue;
        }
        push(buf.data(), (uint32_t)n);
        std::this_thread::sleep_for(std::chrono::milliseconds(130));
    }
}

void ReplaySource::close()
{
    if (m_file) {
        fclose(m_file);
        m_file = nullptr;
    }
}

// ── RtlSdrSource ──────────────────────────────────────────────────────────────

#ifdef LPT_WITH_RTLSDR
static const uint32_t ADSB_FREQ_HZ     = 1090000000U;
static const uint32_t ADSB_SAMPLE_RATE = 2000000U;

RtlSdrSource::RtlSdrSource(DspLoopFn dsp, int gain_tenth_db)
    : IqSource(dsp)
    , m_gain_tenth_db(gain_tenth_db)
{
}

bool RtlSdrSource::open()
{
    if (rtlsdr_init(ADSB_FREQ_HZ, ADSB_SAMPLE_RATE, m_gain_tenth_db) < 0) {
        fprintf(stderr, "rtlsdr_init failed — is an RTL-SDR dongle attached?\n");
        fprintf(stderr, "Tip: use --source net or --replay <file> to run without hardware.\n");
        return false;
    }
    return true;
}

void RtlSdrSource::feed()
{
    rtlsdr_start([this](const uint8_t* buf, uint32_t len) { push(buf, len); });
}

void RtlSdrSource::interrupt()
{
    rtlsdr_stop();
}

void RtlSdrSource::close()
{
    rtlsdr_close();
}
#endif
