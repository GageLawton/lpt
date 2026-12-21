#include "server.h"
#include "server_utils.h"
#include "../tracker/aircraft_table.h"
#include "httplib.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <chrono>

static httplib::Server* g_svr = nullptr;

static std::string read_file(const std::string& path)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "";
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0) {
        fclose(f);
        return "";
    }
    rewind(f);
    std::string buf((size_t)sz, '\0');
    if (fread(&buf[0], 1, (size_t)sz, f) != (size_t)sz) buf.clear();
    fclose(f);
    return buf;
}

void server_run(const ServerConfig& cfg, std::mutex& table_mutex, WebStats& stats)
{
    httplib::Server svr;
    g_svr = &svr;

    // Root — serve index.html
    svr.Get("/", [&](const httplib::Request&, httplib::Response& res) {
        std::string body = read_file(cfg.web_dir + "/index.html");
        if (body.empty()) {
            res.status = 404;
            res.set_content("Not found", "text/plain");
            return;
        }
        res.set_content(body, "text/html");
    });

    // SSE stream — push aircraft state ~1/sec
    svr.Get("/events", [&](const httplib::Request&, httplib::Response& res) {
        res.set_header("Cache-Control", "no-cache");
        res.set_header("X-Accel-Buffering", "no");
        res.set_chunked_content_provider(
            "text/event-stream", [&](size_t, httplib::DataSink& sink) -> bool {
                using namespace std::chrono;
                uint64_t now_ms
                    = (uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch())
                          .count();

                // planes      → aircraft with a decoded position fix
                // partialPlanes → aircraft heard via callsign/squawk/emergency
                //                 frames only (TC28, DF5/DF21, TC1-4) before
                //                 the first CPR pair has resolved a position.
                struct AcCtx {
                    std::string* planes;
                    std::string* partials;
                    uint64_t     now_ms;
                };
                std::string planes_json, partials_json;
                AcCtx       ac_ctx = {&planes_json, &partials_json, now_ms};
                {
                    std::lock_guard<std::mutex> lk(table_mutex);
                    table_for_each(
                        [](const Aircraft* ac, void* ctx) {
                            auto*        c    = static_cast<AcCtx*>(ctx);
                            std::string* dest = nullptr;
                            if (ac->position_valid) {
                                dest = c->planes;
                            } else if (ac->squawk != 0 || ac->emergency_state != 0
                                       || ac->callsign[0] != 0) {
                                dest = c->partials;
                            }
                            if (!dest) return;
                            if (!dest->empty()) *dest += ",";
                            *dest += aircraft_to_json(ac, c->now_ms);
                        },
                        &ac_ctx);
                }

                uint64_t t0        = stats.start_ms.load();
                uint64_t uptime_ms = (t0 > 0 && now_ms > t0) ? now_ms - t0 : 0;

                std::string label_esc  = json_escape(cfg.receiver_label);
                std::string source_esc = json_escape(cfg.source);
                // DSP-only counters are null when the source has no DSP (net).
                char crc_fail[16] = "null", buf_ovf[16] = "null", buf_fill[16] = "null";
                if (cfg.dsp_stats) {
                    snprintf(crc_fail, sizeof(crc_fail), "%u", stats.crc_fail_last_sec.load());
                    snprintf(buf_ovf, sizeof(buf_ovf), "%u", stats.buf_overflows.load());
                    snprintf(buf_fill, sizeof(buf_fill), "%u", stats.buf_fill_pct.load());
                }
                // Internet-feed fields: null for local sources.
                std::string provider     = cfg.provider.empty()
                        ? std::string("null")
                        : "\"" + json_escape(cfg.provider) + "\"";
                char        poll_age[24] = "null";
                uint64_t    last_update  = stats.last_update_ms.load();
                if (last_update > 0 && now_ms >= last_update)
                    snprintf(poll_age, sizeof(poll_age), "%llu",
                             (unsigned long long)(now_ms - last_update));
                char hdr[1024];
                snprintf(hdr, sizeof(hdr),
                         "{\"receiver\":{\"lat\":%.6f,\"lon\":%.6f,\"label\":\"%s\"},"
                         "\"stats\":{\"source\":\"%s\",\"msgsTotal\":%llu,\"msgsLastSec\":%u,"
                         "\"crcFailLastSec\":%s,\"uptimeSec\":%.1f,\"bufOverflows\":%s,"
                         "\"bufFillPct\":%s,\"linkUp\":%s,\"provider\":%s,"
                         "\"pollAgeMs\":%s},"
                         "\"planes\":[",
                         cfg.center_lat, cfg.center_lon, label_esc.c_str(), source_esc.c_str(),
                         (unsigned long long)stats.msgs_total.load(),
                         (unsigned int)stats.msgs_last_sec.load(), crc_fail, uptime_ms / 1000.0,
                         buf_ovf, buf_fill, stats.link_up.load() ? "true" : "false",
                         provider.c_str(), poll_age);

                std::string event = "data: ";
                event += hdr;
                event += planes_json;
                event += "],\"partialPlanes\":[";
                event += partials_json;
                event += "]}\n\n";

                if (!sink.write(event.c_str(), event.size())) return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                return true;
            });
    });

    // Aircraft selection — client POSTs when user clicks a blip
    svr.Post(R"(/select/([0-9A-Fa-f]+))", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("ok", "text/plain");
    });

    // Static file handler (catch-all, must be last)
    svr.Get(R"(/(.+))", [&](const httplib::Request& req, httplib::Response& res) {
        std::string path = cfg.web_dir + "/" + req.matches[1].str();
        // Prevent path traversal
        if (path.find("..") != std::string::npos) {
            res.status = 400;
            return;
        }
        std::string body = read_file(path);
        if (body.empty()) {
            res.status = 404;
            res.set_content("Not found", "text/plain");
            return;
        }
        res.set_content(body, mime_for(path));
    });

    svr.listen("0.0.0.0", cfg.port);
    g_svr = nullptr;
}

void server_stop()
{
    if (g_svr) g_svr->stop();
}
