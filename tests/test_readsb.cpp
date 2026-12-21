// Unit tests for the internet-feed adapter: JSON parser, readsb → Aircraft
// mapping (against a checked-in adsb.lol /v2/point response), URL building
// and back-off. CHECK always evaluates, even with NDEBUG.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "source/json.h"
#include "source/readsb.h"
#include "source/net_source.h"
#include "tracker/aircraft_table.h"

static int g_failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);               \
            g_failures++;                                                                          \
        }                                                                                          \
    } while (0)

static bool near(double a, double b, double eps = 1e-6)
{
    return std::fabs(a - b) < eps;
}

static std::string read_file(const char* path)
{
    std::string out;
    FILE*       f = fopen(path, "rb");
    if (!f) return out;
    char   buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

static const ReadsbAircraft* find(const ReadsbResponse& r, uint32_t icao)
{
    for (const auto& a : r.aircraft)
        if (a.icao == icao) return &a;
    return nullptr;
}

struct Collect {
    int count = 0;
};

static int table_count()
{
    Collect c;
    table_for_each([](const Aircraft*, void* ctx) { static_cast<Collect*>(ctx)->count++; }, &c);
    return c.count;
}

static void test_json()
{
    JsonValue   v;
    std::string err;
    CHECK(json_parse(R"({"a":[1,-2.5e2,true,false,null],"s":"x\"\u00e9\ud83d\ude00"})", v, &err));
    CHECK(v.is_object());
    const JsonValue* a = v.get("a");
    CHECK(a && a->is_array() && a->array.size() == 5);
    if (a && a->array.size() == 5) {
        CHECK(near(a->array[0].number, 1));
        CHECK(near(a->array[1].number, -250));
        CHECK(a->array[2].b && !a->array[3].b && a->array[4].is_null());
    }
    const JsonValue* s = v.get("s");
    CHECK(s && s->str == "x\"\xC3\xA9\xF0\x9F\x98\x80");
    CHECK(v.get("missing") == nullptr);

    const char* bad[] = {"",        "{",           "{\"a\":}", "[1,]",  "{\"a\":1}x", "01",
                         "\"\\x\"", "\"\\ud800\"", "nul",      "[1 2]", "\"a\nb\"",   "-"};
    for (const char* b : bad) {
        err.clear();
        CHECK(!json_parse(b, v, &err));
        CHECK(!err.empty());
    }

    std::string deep(100, '['); // nesting cap
    deep += std::string(100, ']');
    CHECK(!json_parse(deep, v, &err));
}

static void test_sample_file()
{
    std::string body = read_file(LPT_TEST_DATA_DIR "/readsb_point.json");
    CHECK(!body.empty());
    ReadsbResponse resp;
    std::string    err;
    CHECK(readsb_parse(body, resp, &err));
    CHECK(resp.aircraft.size() == 8);
    CHECK(resp.skipped == 0);
    CHECK(resp.now_s > 1.7e9 && resp.now_s < 1.9e9); // ms → s

    // Airborne: ANA179
    const ReadsbAircraft* ana = find(resp, 0x86d572);
    CHECK(ana != nullptr);
    if (ana) {
        CHECK(strcmp(ana->callsign, "ANA179") == 0); // trailing spaces trimmed
        CHECK(ana->has_pos && near(ana->lat, 47.454025) && near(ana->lon, -122.929115));
        CHECK(ana->has_alt && !ana->on_ground && ana->alt_ft == 37975);
        CHECK(ana->has_gs && near(ana->gs_kt, 422.6, 1e-3));
        CHECK(ana->has_track && near(ana->track_deg, 307.11, 1e-3));
        CHECK(ana->has_vrate && ana->vrate_fpm == -72);
        CHECK(ana->squawk == 4250);
        CHECK(ana->emitter_cat == ((4 << 3) | 5)); // "A5"
        CHECK(ana->emergency == 0);
        CHECK(ana->messages == 117667);
        CHECK(near(ana->seen_s, 0.1) && near(ana->seen_pos_s, 0.069));
    }

    // On the ground: "alt_baro":"ground", heading from true_heading (no track)
    const ReadsbAircraft* gnd = find(resp, 0xa657b9);
    CHECK(gnd != nullptr);
    if (gnd) {
        CHECK(gnd->on_ground && gnd->has_alt && gnd->alt_ft == 0);
        CHECK(gnd->has_track && near(gnd->track_deg, 90));
        CHECK(!gnd->has_vrate);
    }

    // No callsign, no squawk, no category
    const ReadsbAircraft* anon = find(resp, 0xa3c51a);
    CHECK(anon != nullptr);
    if (anon) {
        CHECK(anon->callsign[0] == '\0');
        CHECK(anon->squawk == 0 && anon->emitter_cat == 0);
        CHECK(near(anon->seen_s, 8.4));
    }
}

static void test_edge_records()
{
    const char*    body = R"({"ac":[
        {"hex":"~2a0001","lat":1,"lon":2},
        {"hex":"zzzzzz"},
        {"flight":"NOHEX"},
        42,
        {"hex":"000000"},
        {"hex":"ABCDEF","emergency":"unlawful","squawk":"7500","category":"D1","alt_geom":1200,
         "geom_rate":640,"mag_heading":12.5,"lat":95,"lon":0,"flight":"LONGCALLSIGN"},
        {"hex":"a00002","squawk":"7789","category":"E9","emergency":"bogus","alt_baro":"x",
         "gs":"fast","seen":-1}
    ],"now":1700000000})";
    ReadsbResponse resp;
    CHECK(readsb_parse(body, resp));
    CHECK(resp.aircraft.size() == 2);
    CHECK(resp.skipped == 5);
    CHECK(near(resp.now_s, 1700000000)); // already seconds

    const ReadsbAircraft* e = find(resp, 0xABCDEF);
    CHECK(e != nullptr);
    if (e) {
        CHECK(e->emergency == 5 && e->squawk == 7500);
        CHECK(e->emitter_cat == ((1 << 3) | 1)); // "D1"
        CHECK(e->has_alt && e->alt_ft == 1200); // alt_geom fallback
        CHECK(e->has_vrate && e->vrate_fpm == 640); // geom_rate fallback
        CHECK(e->has_track && near(e->track_deg, 12.5)); // mag_heading fallback
        CHECK(!e->has_pos); // lat out of range
        CHECK(strcmp(e->callsign, "LONGCALL") == 0); // 8 chars max
    }
    const ReadsbAircraft* g = find(resp, 0xa00002);
    CHECK(g != nullptr);
    if (g) {
        CHECK(g->squawk == 0); // '8'/'9' are not octal
        CHECK(g->emitter_cat == 0 && g->emergency == 0);
        CHECK(!g->has_alt && !g->has_gs);
        CHECK(g->seen_s == 0.0 && g->seen_pos_s < 0);
    }

    std::string err;
    CHECK(!readsb_parse("{\"msg\":\"no ac\"}", resp, &err) && !err.empty());
    CHECK(!readsb_parse("[1,2]", resp, &err));
    CHECK(!readsb_parse("<html>502 Bad Gateway</html>", resp, &err));
    CHECK(err.find("malformed JSON") == 0);
    CHECK(readsb_parse("{\"aircraft\":[]}", resp)); // local readsb aircraft.json
    CHECK(resp.aircraft.empty());
}

static void test_apply()
{
    const uint64_t TIMEOUT = 60000;
    uint64_t       now     = 1000000;

    ReadsbAircraft r;
    r.icao    = 0x123456;
    r.has_pos = true;
    r.lat     = 47.0;
    r.lon     = -122.0;
    r.has_alt = true;
    r.alt_ft  = 5000;
    r.has_gs  = true;
    r.gs_kt   = 250;
    strcpy(r.callsign, "TEST1");
    r.squawk     = 1200;
    r.seen_s     = 2.0;
    r.seen_pos_s = 3.0;
    CHECK(readsb_apply(r, now, TIMEOUT));

    Aircraft* ac = table_lookup(0x123456);
    CHECK(ac != nullptr);
    if (!ac) return;
    CHECK(ac->position_valid && near(ac->lat, 47.0) && near(ac->lon, -122.0));
    CHECK(ac->last_seen_ms == now - 2000);
    CHECK(ac->last_position_ms == now - 3000);
    CHECK(ac->altitude_ft == 5000 && ac->has_altitude);
    CHECK(near(ac->groundspeed_kt, 250) && ac->has_speed);
    CHECK(!ac->has_heading && !ac->has_vert_rate);
    CHECK(strcmp(ac->callsign, "TEST1") == 0 && ac->squawk == 1200);
    CHECK(ac->trail_len == 1);

    // Same position again (next poll): no duplicate trail point, but fresher fix.
    now += 10000;
    r.seen_pos_s = 0.5;
    CHECK(readsb_apply(r, now, TIMEOUT));
    CHECK(ac->trail_len == 1);
    CHECK(ac->last_position_ms == now - 500);

    // Moved: trail accumulates across polls.
    now += 10000;
    r.lat = 47.05;
    CHECK(readsb_apply(r, now, TIMEOUT));
    CHECK(ac->trail_len == 2 && near(ac->lat, 47.05));

    // An older fix than the one we hold is ignored.
    r.lat        = 46.0;
    r.seen_pos_s = 30.0;
    CHECK(readsb_apply(r, now, TIMEOUT));
    CHECK(near(ac->lat, 47.05) && ac->trail_len == 2);

    // Emergency set and cleared by the provider.
    r.emergency = 1;
    readsb_apply(r, now, TIMEOUT);
    CHECK(ac->emergency_state == 1);
    r.emergency = 0;
    readsb_apply(r, now, TIMEOUT);
    CHECK(ac->emergency_state == 0);

    // A record already older than the timeout is not (re)created.
    ReadsbAircraft stale;
    stale.icao   = 0x654321;
    stale.seen_s = 61.0;
    CHECK(!readsb_apply(stale, now, TIMEOUT));
    CHECK(table_lookup(0x654321) == nullptr);

    // Normal expiry applies: nothing heard for > timeout → gone.
    CHECK(table_count() == 1);
    table_expire(now + TIMEOUT + 5000, TIMEOUT);
    CHECK(table_count() == 0);
}

static void test_url_and_backoff()
{
    NetUrl      u;
    std::string err;
    CHECK(net_build_url(LPT_NET_DEFAULT_URL, 47.45, -122.3, 50, u, &err));
    CHECK(u.https && u.scheme_host_port == "https://api.adsb.lol");
    CHECK(u.path == "/v2/point/47.450000/-122.300000/50");
    CHECK(u.host == "api.adsb.lol" && net_provider_name(u.host) == "adsb.lol");

    CHECK(net_build_url("http://localhost:8090/v2/point/{lat}/{lon}/{radius}?x=1", 1, 2, 3, u));
    CHECK(!u.https && u.scheme_host_port == "http://localhost:8090");
    CHECK(u.path == "/v2/point/1.000000/2.000000/3?x=1" && u.host == "localhost");
    CHECK(net_provider_name("localhost") == "localhost");

    CHECK(net_build_url("https://example.org", 0, 0, 1, u) && u.path == "/");
    CHECK(!net_build_url("ftp://example.org/x", 0, 0, 1, u, &err) && !err.empty());
    CHECK(!net_build_url("api.adsb.lol/v2", 0, 0, 1, u));
    CHECK(!net_build_url("https:///v2", 0, 0, 1, u));

    CHECK(near(net_next_delay_s(10, 0, 0), 10));
    CHECK(near(net_next_delay_s(10, 1, 0), 20));
    CHECK(near(net_next_delay_s(10, 3, 0), 80));
    CHECK(near(net_next_delay_s(10, 20, 0), 300)); // capped
    CHECK(near(net_next_delay_s(10, 1, 3600), 3600)); // Retry-After wins when longer
    CHECK(near(net_next_delay_s(10, 1, 1e30), 86400)); // capped at 24 h
    CHECK(near(net_next_delay_s(10, 0, 1), 10)); // ...but never shortens
}

int main()
{
    test_json();
    test_sample_file();
    test_edge_records();
    test_apply();
    test_url_and_backoff();
    if (g_failures) {
        fprintf(stderr, "test_readsb: %d check(s) failed\n", g_failures);
        return 1;
    }
    printf("test_readsb: all checks passed\n");
    return 0;
}
