#pragma once
#include "source.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace httplib
{
class Client;
}

// Default provider: adsb.lol (keyless, ODbL-licensed data). Any readsb-format
// /v2/point endpoint works: {lat} {lon} {radius} are substituted.
#define LPT_NET_DEFAULT_URL "https://api.adsb.lol/v2/point/{lat}/{lon}/{radius}"

struct NetConfig {
    std::string url        = LPT_NET_DEFAULT_URL;
    int         radius_nm  = 50; // adsb.lol caps at 250
    double      interval_s = 10.0; // keyless adsb.lol quota: 500 requests/day/IP
    std::string api_key; // sent as x-api-key when non-empty
};

// A URL template split for httplib::Client.
struct NetUrl {
    std::string scheme_host_port; // "https://api.adsb.lol"
    std::string path; // "/v2/point/47.450000/-122.300000/50"
    std::string host; // "api.adsb.lol"
    bool        https = false;
};

// Substitute {lat} {lon} {radius} and split; false (with err) on a bad URL.
bool net_build_url(const std::string& tmpl, double lat, double lon, int radius_nm, NetUrl& out,
                   std::string* err = nullptr);

// Display name for a provider host: "api.adsb.lol" → "adsb.lol".
std::string net_provider_name(const std::string& host);

// Seconds to wait before the next poll after `failures` consecutive failures
// (0 = success). Exponential from interval_s, capped at 300 s; a server
// Retry-After (seconds, > 0) wins when longer, capped at 24 h.
double net_next_delay_s(double interval_s, int failures, double retry_after_s);

// Polls an internet readsb-format API and merges aircraft into the table.
// Errors (network, HTTP 429/5xx, malformed JSON) are logged, backed off and
// reported as stats.linkUp = false; they never stop the source.
class NetSource : public Source
{
public:
    explicit NetSource(NetConfig cfg);
    ~NetSource() override;

    bool        start(SourceContext& ctx) override;
    void        stop() override;
    const char* name() const override
    {
        return "net";
    }
    SourceStats stats() const override
    {
        return {false};
    }

    // Provider display name, valid after start(): "adsb.lol".
    const std::string& provider() const
    {
        return m_provider;
    }

private:
    void run();
    bool poll(double& retry_after_s);

    NetConfig               m_cfg;
    NetUrl                  m_url;
    std::string             m_provider;
    SourceContext*          m_ctx = nullptr;
    std::atomic<bool>       m_running {false};
    std::thread             m_thread;
    std::mutex              m_wait_mutex;
    std::condition_variable m_wait_cv;
    httplib::Client*        m_active_client = nullptr; // in-flight request; guarded by m_wait_mutex
};
