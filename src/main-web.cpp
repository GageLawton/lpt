#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <thread>
#include <atomic>
#include <mutex>
#include <vector>
#include <chrono>
#include <climits>
#include <cmath>
#include <string>
#include <csignal>
#include <unordered_map>
#include <memory>

#include "types.h"
#include "radio/ring_buffer.h"
#include "dsp/mag.h"
#include "dsp/preamble.h"
#include "dsp/demod.h"
#include "decoder/modes.h"
#include "decoder/crc.h"
#include "decoder/cpr.h"
#include "decoder/altitude.h"
#include "decoder/velocity.h"
#include "decoder/callsign.h"
#include "decoder/surface.h"
#include "decoder/squawk.h"
#include "tracker/aircraft_table.h"
#include "web/server.h"
#include "source/source.h"
#include "source/iq_source.h"
#include "source/net_source.h"

static std::atomic<bool> g_running {true};
static std::mutex        g_table_mutex;
static WebStats          g_stats;
static double            g_center_lat    = 37.7749;
static double            g_center_lon    = -122.4194;
static uint32_t          g_timeout_ms    = 60000;
static int               g_gain_tenth_db = -1; // -1 = auto AGC

static uint64_t now_ms()
{
    using namespace std::chrono;
    return (uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// DspLoopFn for IqSource (rtlsdr, replay): decode IQ from ring into the table.
static void dsp_thread_fn(RingBuffer& ring, const std::atomic<bool>& running, SourceContext& ctx)
{
    struct CprEntry {
        uint32_t lat_even {0}, lon_even {0};
        uint32_t lat_odd {0}, lon_odd {0};
        uint64_t t_even {0}, t_odd {0};
        bool     has_even {false}, has_odd {false};
    };
    static std::unordered_map<uint32_t, CprEntry> cpr_cache;

    const uint32_t CHUNK   = 262144;
    const uint32_t MAG_LEN = CHUNK / 2;

    std::vector<uint8_t> raw(CHUNK);
    std::vector<float>   mag(MAG_LEN);

    uint64_t sec_start         = now_ms();
    uint32_t msgs_this_sec     = 0;
    uint32_t crc_fail_this_sec = 0;

    while (running) {
        // Evict stale CPR cache entries every ~5 s
        {
            static uint64_t last_purge = 0;
            uint64_t        now        = now_ms();
            if (now - last_purge >= 5000) {
                for (auto it = cpr_cache.begin(); it != cpr_cache.end();) {
                    uint64_t age = std::max(it->second.t_even, it->second.t_odd);
                    it           = (now - age > 60000) ? cpr_cache.erase(it) : std::next(it);
                }
                last_purge = now;
            }
        }

        uint32_t got = rb_pop(&ring, raw.data(), CHUNK);
        if (got < 32) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }

        iq_to_mag(raw.data(), got, mag.data());
        uint32_t mag_len = got / 2;
        uint32_t pos     = 0;

        // 2 samples per bit: a frame is 16 preamble samples + 56 or 112 bits * 2.
        while (pos + 16 + 56 * DEMOD_SAMPLES_PER_BIT <= mag_len) {
            int pre = preamble_search(mag.data() + pos, mag_len - pos);
            if (pre < 0) break;
            // A rejected frame resumes one sample after its preamble, not after the
            // 16 samples: a false hit in noise can overlap the real preamble.
            uint32_t retry = pos + (uint32_t)pre + 1;
            pos += (uint32_t)pre + 16;

            // Frame length comes from the DF field (DF >= 16 → 112 bits), not
            // from how many samples are left in the buffer.
            uint8_t raw_bytes[14] = {};
            uint8_t frame_len     = demod_frame(mag.data() + pos, mag_len - pos, raw_bytes);
            if (frame_len == 0) {
                pos = retry;
                continue;
            }

            // ── DF5 / DF21: surveillance replies carrying Mode A squawk ──
            // These frames use address-parity (AP = ICAO XOR CRC), so
            // modes_parse CRC check would reject them. Handle separately.
            uint8_t raw_df = (raw_bytes[0] >> 3) & 0x1F;
            if (raw_df == 5 || raw_df == 21) {
                // Recover ICAO: AP = ICAO XOR CRC(payload); ICAO = CRC XOR AP
                uint32_t icao     = modes_ap_icao(raw_bytes, frame_len);
                bool     accepted = false;
                if (icao != 0) {
                    // Only update existing tracks — DF5/DF21 use AP parity,
                    // so any recovered ICAO that isn't already known is just noise.
                    std::lock_guard<std::mutex> lk(g_table_mutex);
                    if (Aircraft* ac = table_lookup(icao)) {
                        accepted     = true;
                        uint16_t sqk = decode_mode_a(modes_id_field(raw_bytes));
                        if (sqk != 0) ac->squawk = sqk;
                        ac->last_seen_ms = now_ms();
                        ac->msgs_rx++;
                        msgs_this_sec++;
                    }
                }
                // AP replies can't be CRC-checked, so a false preamble in noise
                // often "decodes" as DF5/DF21. Only skip past the frame when it
                // matched a known aircraft; otherwise resume at the retry
                // point, or the noise swallows the real reply right after it.
                if (accepted)
                    pos += (uint32_t)frame_len * 8 * DEMOD_SAMPLES_PER_BIT;
                else
                    pos = retry;
                continue;
            }

            ModeSFrame frame {};
            if (!modes_parse(raw_bytes, frame_len, &frame)) {
                crc_fail_this_sec++;
                pos = retry;
                continue;
            }
            // Only DF17/18 carry an ICAO in the clear (modes_parse leaves icao=0
            // for everything else); never create an ICAO 000000 ghost track.
            if (frame.icao == 0) {
                pos += (uint32_t)frame_len * 8 * DEMOD_SAMPLES_PER_BIT;
                continue;
            }

            uint8_t        tc = modes_tc(&frame);
            const uint8_t* me = frame.data + 4;
            uint64_t       ts = now_ms();

            std::lock_guard<std::mutex> lk(g_table_mutex);
            Aircraft*                   ac = table_upsert(frame.icao, ts);
            msgs_this_sec++;

            if ((tc >= 9 && tc <= 18) || (tc >= 20 && tc <= 22)) {
                // ── Airborne position: TC 9-18 (baro alt), TC 20-22 (GNSS alt) ──
                int      odd = (me[2] >> 2) & 1;
                uint32_t lat_cpr
                    = ((uint32_t)(me[2] & 0x03) << 15) | ((uint32_t)me[3] << 7) | (me[4] >> 1);
                uint32_t lon_cpr
                    = ((uint32_t)(me[4] & 0x01) << 16) | ((uint32_t)me[5] << 8) | me[6];

                // Update global CPR cache
                CprEntry& entry = cpr_cache[frame.icao];
                if (odd) {
                    entry.lat_odd = lat_cpr;
                    entry.lon_odd = lon_cpr;
                    entry.t_odd   = ts;
                    entry.has_odd = true;
                } else {
                    entry.lat_even = lat_cpr;
                    entry.lon_even = lon_cpr;
                    entry.t_even   = ts;
                    entry.has_even = true;
                }

                double lat, lon;
                bool   decoded = false;

                // Try global decode first (requires recent even+odd pair)
                if (entry.has_even && entry.has_odd) {
                    uint64_t age_diff = entry.t_even > entry.t_odd ? entry.t_even - entry.t_odd
                                                                   : entry.t_odd - entry.t_even;
                    if (age_diff <= 10000) {
                        if (cpr_decode_global(entry.lat_even, entry.lon_even, entry.lat_odd,
                                              entry.lon_odd, odd, &lat, &lon)) {
                            ac->lat            = lat;
                            ac->lon            = lon;
                            ac->position_valid = true;
                            decoded            = true;
                        }
                    }
                }

                // Fall back to local decode
                if (!decoded) {
                    double ref_lat = ac->position_valid ? ac->lat : g_center_lat;
                    double ref_lon = ac->position_valid ? ac->lon : g_center_lon;
                    if (cpr_decode_local(lat_cpr, lon_cpr, odd, ref_lat, ref_lon, &lat, &lon)) {
                        ac->lat            = lat;
                        ac->lon            = lon;
                        ac->position_valid = true;
                        decoded            = true;
                    }
                }

                if (decoded) {
                    ac->last_position_ms      = ts;
                    ac->trail[ac->trail_head] = {ac->lat, ac->lon};
                    ac->trail_head            = (ac->trail_head + 1) % TRAIL_MAX;
                    if (ac->trail_len < TRAIL_MAX) ac->trail_len++;
                }

                // Altitude
                uint16_t alt_raw = ((uint16_t)me[1] << 4) | (me[2] >> 4);
                if (tc <= 18) {
                    // TC 9-18: Gillham/Gray-coded barometric altitude
                    int32_t alt = altitude_decode_gillham(alt_raw);
                    if (alt != INT32_MIN) ac->altitude_ft = alt;
                } else {
                    // TC 20-22: GNSS altitude in metres, plain integer
                    if (alt_raw != 0) ac->altitude_ft = (int32_t)(alt_raw * 3.28084f);
                }

            } else if (tc >= 5 && tc <= 8) {
                // ── Surface position: taxiing aircraft ──
                double     ref_lat = ac->position_valid ? ac->lat : g_center_lat;
                double     ref_lon = ac->position_valid ? ac->lon : g_center_lon;
                SurfacePos sp;
                if (surface_decode(me, ref_lat, ref_lon, &sp)) {
                    ac->lat            = sp.lat;
                    ac->lon            = sp.lon;
                    ac->groundspeed_kt = sp.speed_kt;
                    if (sp.heading_deg >= 0) ac->heading_deg = sp.heading_deg;
                    ac->position_valid        = true;
                    ac->last_position_ms      = ts;
                    ac->trail[ac->trail_head] = {ac->lat, ac->lon};
                    ac->trail_head            = (ac->trail_head + 1) % TRAIL_MAX;
                    if (ac->trail_len < TRAIL_MAX) ac->trail_len++;
                }

            } else if (tc == 19) {
                // ── Airborne velocity ──
                float   spd, hdg;
                int32_t vr;
                if (velocity_decode(me, &spd, &hdg, &vr)) {
                    ac->groundspeed_kt = spd;
                    if (!std::isnan(hdg)) ac->heading_deg = hdg;
                    ac->vert_rate_fpm = vr;
                }

            } else if (tc >= 1 && tc <= 4) {
                // ── Identification: callsign + emitter category ──
                callsign_decode(me, ac->callsign);
                // Encode category as (TC << 3) | CA, giving unique non-zero values 8-39
                ac->emitter_cat = (uint8_t)((tc << 3) | (me[0] & 0x07));

            } else if (tc == 28) {
                // ── Emergency / Priority Status (sub-type 1) ──
                uint8_t st = me[0] & 0x07;
                if (st == 1) {
                    ac->emergency_state = (me[1] >> 5) & 0x07;
                    // Mode A squawk embedded in TC 28 ST 1 (13 bits)
                    uint16_t id  = ((uint16_t)(me[1] & 0x1F) << 8) | me[2];
                    uint16_t sqk = decode_mode_a(id);
                    if (sqk != 0) ac->squawk = sqk;
                }
            }

            pos += (uint32_t)frame_len * 8 * DEMOD_SAMPLES_PER_BIT;
        }

        uint64_t now = now_ms();
        if (now - sec_start >= 1000) {
            g_stats.msgs_last_sec.store(msgs_this_sec);
            g_stats.msgs_total.fetch_add(msgs_this_sec);
            g_stats.crc_fail_last_sec.store(crc_fail_this_sec);
            // Sample ring buffer fill level (percent)
            uint32_t avail = rb_available(&ring);
            g_stats.buf_fill_pct.store((uint32_t)(avail * 100u / RING_BUFFER_SIZE));
            msgs_this_sec     = 0;
            crc_fail_this_sec = 0;
            sec_start         = now;

            // Expire stale aircraft entries
            std::lock_guard<std::mutex> lk(g_table_mutex);
            table_expire(now, ctx.timeout_ms);
        }
    }
}

static const char* default_source()
{
#ifdef LPT_WITH_RTLSDR
    return "rtlsdr";
#else
    return "net";
#endif
}

static void print_usage(const char* prog)
{
    printf("Usage: %s [OPTIONS]\n\n", prog);
    printf("  --source S     Data source: rtlsdr | replay | net (default: %s)\n", default_source());
    printf("  --port N       HTTP server port (default: 8080)\n");
    printf("  --lat DEG      Receiver latitude in decimal degrees (default: 37.7749)\n");
    printf("  --lon DEG      Receiver longitude in decimal degrees (default: -122.4194)\n");
    printf("  --label STR    Receiver label shown on scope (default: HOME)\n");
    printf("  --gain N       RTL-SDR gain in tenths of dB, e.g. 496 = 49.6 dB (default: auto)\n");
    printf("  --timeout MS   Aircraft expiry window in milliseconds (default: 60000)\n");
    printf("  --replay FILE  Replay raw IQ capture file (implies --source replay)\n");
    printf("\nInternet feed (--source net; needs --lat and --lon):\n");
    printf("  --net-url URL       readsb-format API; {lat} {lon} {radius} are substituted\n");
    printf("                      (default: %s)\n", LPT_NET_DEFAULT_URL);
    printf("  --net-radius NM     Query radius in nautical miles, 1-250 (default: 50)\n");
    printf("  --net-interval S    Seconds between polls, >= 1 (default: 10)\n");
    printf("                      Keyless adsb.lol allows 500 requests/day per IP (~80 min at\n");
    printf("                      10 s); over quota it answers HTTP 429 and lpt backs off.\n");
    printf("  --net-key KEY       API key sent as x-api-key (or set LPT_NET_KEY)\n");
    printf("\n  --help              Print this message and exit\n");
}

// Build the source named by --source. Prints why and returns nullptr when the
// source is unknown or not available in this build.
static std::unique_ptr<Source> make_source(const std::string& kind, const std::string& replay_path,
                                           const NetConfig& net)
{
    if (kind == "replay") {
        if (replay_path.empty()) {
            fprintf(stderr, "--source replay needs --replay FILE\n");
            return nullptr;
        }
        return std::make_unique<ReplaySource>(dsp_thread_fn, replay_path);
    }
    if (kind == "rtlsdr") {
#ifdef LPT_WITH_RTLSDR
        return std::make_unique<RtlSdrSource>(dsp_thread_fn, g_gain_tenth_db);
#else
        fprintf(stderr, "lpt-web was built without RTL-SDR support (LPT_WITH_RTLSDR=OFF).\n");
        fprintf(stderr, "Use --source net or --replay <file>, or rebuild with librtlsdr.\n");
        return nullptr;
#endif
    }
    if (kind == "net") return std::make_unique<NetSource>(net);
    fprintf(stderr, "Unknown --source '%s' (expected rtlsdr, replay or net)\n", kind.c_str());
    return nullptr;
}

int main(int argc, char* argv[])
{
    ServerConfig cfg;
    cfg.center_lat     = 37.7749;
    cfg.center_lon     = -122.4194;
    cfg.receiver_label = "HOME";
    std::string replay_path;
    std::string source_kind; // empty → replay if --replay given, else default_source()
    NetConfig   net;
    bool        lat_set = false, lon_set = false;
    if (const char* key = std::getenv("LPT_NET_KEY")) net.api_key = key;

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--help") {
            print_usage(argv[0]);
            return 0;
        }
        if (i + 1 < argc) {
            if (arg == "--port") {
                cfg.port = std::atoi(argv[++i]);
                continue;
            } else if (arg == "--lat") {
                cfg.center_lat = std::atof(argv[++i]);
                lat_set        = true;
                continue;
            } else if (arg == "--lon") {
                cfg.center_lon = std::atof(argv[++i]);
                lon_set        = true;
                continue;
            } else if (arg == "--label") {
                cfg.receiver_label = argv[++i];
                continue;
            } else if (arg == "--gain") {
                g_gain_tenth_db = std::atoi(argv[++i]);
                continue;
            } else if (arg == "--timeout") {
                g_timeout_ms = (uint32_t)std::atoi(argv[++i]);
                continue;
            } else if (arg == "--replay") {
                replay_path = argv[++i];
                continue;
            } else if (arg == "--source") {
                source_kind = argv[++i];
                continue;
            } else if (arg == "--net-url") {
                net.url = argv[++i];
                continue;
            } else if (arg == "--net-radius") {
                net.radius_nm = std::atoi(argv[++i]);
                continue;
            } else if (arg == "--net-interval") {
                net.interval_s = std::atof(argv[++i]);
                continue;
            } else if (arg == "--net-key") {
                net.api_key = argv[++i];
                continue;
            }
        }
        fprintf(stderr, "Unknown option: %s\n", arg.c_str());
        print_usage(argv[0]);
        return 1;
    }

    if (!replay_path.empty()) {
        if (source_kind.empty()) source_kind = "replay";
        if (source_kind != "replay") {
            fprintf(stderr, "--replay FILE conflicts with --source %s\n", source_kind.c_str());
            return 1;
        }
    }
    if (source_kind.empty()) source_kind = default_source();
    if (source_kind == "net") {
        if (!lat_set || !lon_set) {
            fprintf(stderr, "--source net needs --lat and --lon (the centre of the query).\n");
            return 1;
        }
        if (net.radius_nm < 1 || net.radius_nm > 250) {
            fprintf(stderr, "--net-radius must be 1-250 nm\n");
            return 1;
        }
        if (!(net.interval_s >= 1.0)) {
            fprintf(stderr, "--net-interval must be >= 1 s\n");
            return 1;
        }
    }

    std::unique_ptr<Source> source = make_source(source_kind, replay_path, net);
    if (!source) return 1;
    cfg.source    = source->name();
    cfg.dsp_stats = source->stats().dsp;

    g_center_lat = cfg.center_lat;
    g_center_lon = cfg.center_lon;

    printf("lpt-web — ADS-B Browser Tracker\n");
    printf("Receiver : %.4f, %.4f (%s)\n", cfg.center_lat, cfg.center_lon,
           cfg.receiver_label.c_str());
    printf("Source   : %s\n", source->name());
    if (!replay_path.empty()) printf("Replay   : %s\n", replay_path.c_str());
    printf("Web UI   : http://localhost:%d\n", cfg.port);
    printf("Timeout  : %u ms\n", g_timeout_ms);

    g_stats.start_ms.store(now_ms());

    static volatile sig_atomic_t g_got_signal = 0;
    struct sigaction             sa {
    };
    sa.sa_handler = [](int) { g_got_signal = 1; };
    sa.sa_flags   = SA_RESTART;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    SourceContext ctx {g_table_mutex, g_stats, cfg.center_lat, cfg.center_lon, g_timeout_ms};
    if (!source->start(ctx)) return 1;
    if (auto* ns = dynamic_cast<NetSource*>(source.get())) {
        cfg.provider = ns->provider();
        printf("Provider : %s every %.0f s, %d nm radius%s\n", ns->provider().c_str(),
               net.interval_s, net.radius_nm, net.api_key.empty() ? " (keyless)" : "");
        if (cfg.provider == "adsb.lol" && net.api_key.empty() && net.interval_s < 172.8)
            fprintf(
                stderr,
                "Warning  : keyless adsb.lol allows 500 requests/day per IP; polling every %.0f s\n"
                "           uses that up in about %.0f min, and the feed can then stay down for\n"
                "           the rest of the day. Use --net-interval 173 or --net-key.\n",
                net.interval_s, 500.0 * net.interval_s / 60.0);
    }

    std::thread watcher([]() {
        while (!g_got_signal && g_running)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        g_running = false;
        server_stop();
    });

    server_run(cfg, g_table_mutex, g_stats);

    g_running = false;
    watcher.join();
    source->stop(); // stop feeder → join → close input → join DSP
    return 0;
}
