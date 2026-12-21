#include "net_source.h"
#include "readsb.h"
#include "tracker/aircraft_table.h"
#include "web/server.h"

#include "httplib.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

static uint64_t steady_ms()
{
    using namespace std::chrono;
    return (uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

static void replace_all(std::string& s, const std::string& from, const std::string& to)
{
    for (size_t pos = s.find(from); pos != std::string::npos; pos = s.find(from, pos + to.size()))
        s.replace(pos, from.size(), to);
}

bool net_build_url(const std::string& tmpl, double lat, double lon, int radius_nm, NetUrl& out,
                   std::string* err)
{
    auto fail = [&](const char* msg) {
        if (err) *err = msg;
        return false;
    };
    std::string url = tmpl;
    char        buf[32];
    snprintf(buf, sizeof(buf), "%.6f", lat);
    replace_all(url, "{lat}", buf);
    snprintf(buf, sizeof(buf), "%.6f", lon);
    replace_all(url, "{lon}", buf);
    snprintf(buf, sizeof(buf), "%d", radius_nm);
    replace_all(url, "{radius}", buf);

    size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos) return fail("URL must start with http:// or https://");
    std::string scheme = url.substr(0, scheme_end);
    if (scheme != "http" && scheme != "https") return fail("URL scheme must be http or https");

    size_t      host_begin = scheme_end + 3;
    size_t      path_begin = url.find('/', host_begin);
    std::string authority  = url.substr(
        host_begin, path_begin == std::string::npos ? std::string::npos : path_begin - host_begin);
    if (authority.empty()) return fail("URL has no host");

    out.https            = scheme == "https";
    out.scheme_host_port = scheme + "://" + authority;
    out.path             = path_begin == std::string::npos ? "/" : url.substr(path_begin);
    size_t colon         = authority.rfind(':');
    out.host             = (colon != std::string::npos && authority.find(']') == std::string::npos)
                    ? authority.substr(0, colon)
                    : authority;
    return true;
}

std::string net_provider_name(const std::string& host)
{
    if (host.compare(0, 4, "api.") == 0 && host.size() > 4) return host.substr(4);
    return host;
}

double net_next_delay_s(double interval_s, int failures, double retry_after_s)
{
    double delay = interval_s;
    if (failures > 0) {
        int shift = std::min(failures, 8);
        delay     = std::min(interval_s * (double)(1 << shift), 300.0);
        delay     = std::max(delay, interval_s);
    }
    if (retry_after_s > delay) delay = std::min(retry_after_s, 86400.0);
    return delay;
}

NetSource::NetSource(NetConfig cfg)
    : m_cfg(std::move(cfg))
{
}

NetSource::~NetSource()
{
    stop();
}

bool NetSource::start(SourceContext& ctx)
{
    if (m_running) return true;
    std::string err;
    if (!net_build_url(m_cfg.url, ctx.center_lat, ctx.center_lon, m_cfg.radius_nm, m_url, &err)) {
        fprintf(stderr, "net: bad --net-url '%s': %s\n", m_cfg.url.c_str(), err.c_str());
        return false;
    }
#ifndef CPPHTTPLIB_OPENSSL_SUPPORT
    if (m_url.https) {
        fprintf(stderr,
                "net: lpt-web was built without OpenSSL, so https:// URLs are unavailable.\n"
                "     Install OpenSSL 3 dev files (e.g. libssl-dev) and rebuild, or pass\n"
                "     an http:// --net-url.\n");
        return false;
    }
#endif
    m_provider = net_provider_name(m_url.host);
    m_ctx      = &ctx;
    m_ctx->stats.link_up.store(false); // until the first successful poll
    m_running = true;
    m_thread  = std::thread([this]() { run(); });
    return true;
}

void NetSource::stop()
{
    if (!m_running.exchange(false)) return;
    {
        std::lock_guard<std::mutex> lk(m_wait_mutex);
        // Abort an in-flight request so shutdown does not wait for its timeout.
        if (m_active_client) m_active_client->stop();
    }
    m_wait_cv.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

// One request. Returns true on success; on failure logs why and sets
// retry_after_s from a 429/503 Retry-After header (0 if none).
bool NetSource::poll(double& retry_after_s)
{
    retry_after_s = 0.0;
    httplib::Client cli(m_url.scheme_host_port);
    cli.set_connection_timeout(5, 0);
    cli.set_read_timeout(10, 0);
    // Never follow redirects: httplib would resend x-api-key to the new host.
    cli.set_follow_location(false);

    httplib::Headers headers = {{"User-Agent", "lpt/1.0 (+https://github.com/GageLawton/lpt)"},
                                {"Accept", "application/json"}};
    if (!m_cfg.api_key.empty()) headers.emplace("x-api-key", m_cfg.api_key);

    {
        std::lock_guard<std::mutex> lk(m_wait_mutex);
        if (!m_running) return false;
        m_active_client = &cli;
    }
    auto res = cli.Get(m_url.path, headers);
    {
        std::lock_guard<std::mutex> lk(m_wait_mutex);
        m_active_client = nullptr;
    }
    if (!m_running) return false;
    if (!res) {
        fprintf(stderr, "net: %s: %s\n", m_provider.c_str(),
                httplib::to_string(res.error()).c_str());
        return false;
    }
    if (res->status != 200) {
        if (res->has_header("Retry-After"))
            retry_after_s = std::atof(res->get_header_value("Retry-After").c_str());
        if (res->status == 429)
            fprintf(stderr, "net: %s: HTTP 429 rate limited (quota exceeded)%s\n",
                    m_provider.c_str(), m_cfg.api_key.empty() ? " — see --net-key" : "");
        else if (res->status >= 300 && res->status < 400)
            fprintf(stderr, "net: %s: HTTP %d redirect to %s not followed — set --net-url to it\n",
                    m_provider.c_str(), res->status, res->get_header_value("Location").c_str());
        else
            fprintf(stderr, "net: %s: HTTP %d\n", m_provider.c_str(), res->status);
        return false;
    }

    ReadsbResponse resp;
    std::string    err;
    if (!readsb_parse(res->body, resp, &err)) {
        fprintf(stderr, "net: %s: %s\n", m_provider.c_str(), err.c_str());
        return false;
    }

    uint64_t now     = steady_ms();
    uint32_t applied = 0;
    {
        std::lock_guard<std::mutex> lk(m_ctx->table_mutex);
        for (const ReadsbAircraft& r : resp.aircraft)
            if (readsb_apply(r, now, m_ctx->timeout_ms)) applied++;
    }
    m_ctx->stats.msgs_total.fetch_add(applied);
    // Average records per second over the poll interval.
    m_ctx->stats.msgs_last_sec.store((uint32_t)std::lround(applied / m_cfg.interval_s));
    m_ctx->stats.last_update_ms.store(now);
    return true;
}

void NetSource::run()
{
    int      failures    = 0;
    uint64_t next_poll   = 0;
    uint64_t next_expire = 0;

    while (m_running) {
        uint64_t now = steady_ms();
        if (now >= next_poll) {
            double retry_after = 0.0;
            bool   ok          = poll(retry_after);
            bool   was_up      = m_ctx->stats.link_up.exchange(ok);
            failures           = ok ? 0 : failures + 1;
            if (!ok) m_ctx->stats.msgs_last_sec.store(0); // nothing is arriving
            double delay = net_next_delay_s(m_cfg.interval_s, failures, retry_after);
            if (ok && !was_up) printf("net: %s: link up\n", m_provider.c_str());
            if (!ok) fprintf(stderr, "net: retrying in %.0f s\n", delay);
            now       = steady_ms();
            next_poll = now + (uint64_t)(delay * 1000.0);
        }
        if (now >= next_expire) {
            std::lock_guard<std::mutex> lk(m_ctx->table_mutex);
            table_expire(now, m_ctx->timeout_ms);
            next_expire = now + 1000;
        }
        uint64_t wake = std::min(next_poll, next_expire);
        if (wake > now) {
            std::unique_lock<std::mutex> lk(m_wait_mutex);
            m_wait_cv.wait_for(lk, std::chrono::milliseconds(wake - now),
                               [this]() { return !m_running.load(); });
        }
    }
}
