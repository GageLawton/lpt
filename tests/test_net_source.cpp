// NetSource against local fake providers: the API key must not follow a
// redirect, and the message rate must drop to 0 when the feed fails.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "httplib.h"
#include "source/net_source.h"
#include "web/server.h"

static int g_failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);               \
            g_failures++;                                                                          \
        }                                                                                          \
    } while (0)

static bool wait_for(const std::function<bool()>& done)
{
    for (int i = 0; i < 500; i++) {
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

struct FakeProvider {
    httplib::Server svr;
    int             port = 0;
    std::thread     thread;

    void start(httplib::Server::Handler handler)
    {
        svr.Get(".*", std::move(handler));
        port   = svr.bind_to_any_port("127.0.0.1");
        thread = std::thread([this]() { svr.listen_after_bind(); });
        svr.wait_until_ready();
    }
    std::string url() const
    {
        return "http://127.0.0.1:" + std::to_string(port);
    }
    ~FakeProvider()
    {
        svr.stop();
        if (thread.joinable()) thread.join();
    }
};

static const char* TWO_AIRCRAFT = R"({"ac":[{"hex":"a00001"},{"hex":"a00002"}]})";

static void test_redirect_not_followed()
{
    std::atomic<int> target_hits {0}, key_seen {0};
    FakeProvider     target, origin;
    target.start([&](const httplib::Request&, httplib::Response& res) {
        target_hits++;
        res.set_content(TWO_AIRCRAFT, "application/json");
    });
    origin.start([&](const httplib::Request& req, httplib::Response& res) {
        if (req.get_header_value("x-api-key") == "SECRET") key_seen++;
        res.set_redirect(target.url() + "/moved");
    });

    std::mutex    m;
    WebStats      stats;
    SourceContext ctx {m, stats, 1.0, 2.0, 60000};
    NetConfig     cfg;
    cfg.url        = origin.url() + "/v2";
    cfg.interval_s = 0.05;
    cfg.api_key    = "SECRET";
    NetSource src(cfg);
    CHECK(src.start(ctx));
    // The second request means the first poll, redirect included, has finished.
    CHECK(wait_for([&]() { return key_seen >= 2; }));
    src.stop();
    CHECK(target_hits == 0);
    CHECK(!stats.link_up);
    CHECK(stats.msgs_total == 0);
}

static void test_rate_drops_when_link_fails()
{
    std::atomic<bool> healthy {true};
    FakeProvider      provider;
    provider.start([&](const httplib::Request&, httplib::Response& res) {
        if (healthy)
            res.set_content(TWO_AIRCRAFT, "application/json");
        else
            res.status = 500;
    });

    std::mutex    m;
    WebStats      stats;
    SourceContext ctx {m, stats, 1.0, 2.0, 60000};
    NetConfig     cfg;
    cfg.url        = provider.url() + "/v2";
    cfg.interval_s = 0.1;
    NetSource src(cfg);
    CHECK(src.start(ctx));
    CHECK(wait_for([&]() { return stats.link_up.load(); }));
    CHECK(stats.msgs_last_sec == 20); // 2 aircraft every 0.1 s
    healthy = false;
    CHECK(wait_for([&]() { return !stats.link_up; }));
    CHECK(wait_for([&]() { return stats.msgs_last_sec == 0; }));
    src.stop();
}

int main()
{
    test_redirect_not_followed();
    test_rate_drops_when_link_fails();
    if (g_failures) {
        fprintf(stderr, "test_net_source: %d check(s) failed\n", g_failures);
        return 1;
    }
    printf("test_net_source: all checks passed\n");
    return 0;
}
