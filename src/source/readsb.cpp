#include "readsb.h"
#include "json.h"
#include "tracker/aircraft_table.h"

#include <cmath>
#include <cstring>

static bool num(const JsonValue& o, const char* key, double& out)
{
    const JsonValue* v = o.get(key);
    if (!v || !v->is_number() || !std::isfinite(v->number)) return false;
    out = v->number;
    return true;
}

static bool parse_hex24(const std::string& s, uint32_t& out)
{
    if (s.size() != 6) return false; // "~xxxxxx" (non-ICAO / TIS-B) is rejected here
    uint32_t v = 0;
    for (char c : s) {
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f')
            v |= (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v |= (uint32_t)(c - 'A' + 10);
        else
            return false;
    }
    out = v;
    return v != 0;
}

// "A0".."D7" → (TC << 3) | CA, where set A..D = TC 4..1 (DO-260B).
static uint8_t parse_category(const std::string& s)
{
    if (s.size() != 2 || s[0] < 'A' || s[0] > 'D' || s[1] < '0' || s[1] > '7') return 0;
    uint8_t tc = (uint8_t)(4 - (s[0] - 'A'));
    return (uint8_t)((tc << 3) | (uint8_t)(s[1] - '0'));
}

static uint8_t parse_emergency(const std::string& s)
{
    static const char* names[]
        = {"none", "general", "lifeguard", "minfuel", "nordo", "unlawful", "downed", "reserved"};
    for (uint8_t i = 0; i < 8; i++)
        if (s == names[i]) return i;
    return 0;
}

// Four octal digits "0000".."7777" → decimal-digit squawk (7700 → 7700).
static uint16_t parse_squawk(const std::string& s)
{
    if (s.size() != 4) return 0;
    uint16_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '7') return 0;
        v = (uint16_t)(v * 10 + (c - '0'));
    }
    return v;
}

static bool parse_one(const JsonValue& o, ReadsbAircraft& r)
{
    if (!o.is_object()) return false;
    const JsonValue* hex = o.get("hex");
    if (!hex || !hex->is_string() || !parse_hex24(hex->str, r.icao)) return false;

    if (const JsonValue* f = o.get("flight"); f && f->is_string()) {
        size_t n = 0;
        for (char c : f->str) {
            if (n >= 8) break;
            r.callsign[n++] = c;
        }
        while (n > 0 && r.callsign[n - 1] == ' ') r.callsign[--n] = '\0';
    }

    double lat, lon;
    if (num(o, "lat", lat) && num(o, "lon", lon) && lat >= -90 && lat <= 90 && lon >= -180
        && lon <= 180) {
        r.has_pos = true;
        r.lat     = lat;
        r.lon     = lon;
    }

    double d;
    if (const JsonValue* a = o.get("alt_baro"); a && a->is_string() && a->str == "ground") {
        r.has_alt   = true;
        r.on_ground = true;
        r.alt_ft    = 0;
    } else if (num(o, "alt_baro", d) || num(o, "alt_geom", d)) {
        r.has_alt = true;
        r.alt_ft  = (int32_t)std::lround(d);
    }

    if (num(o, "gs", d)) {
        r.has_gs = true;
        r.gs_kt  = (float)d;
    }
    if (num(o, "track", d) || num(o, "true_heading", d) || num(o, "mag_heading", d)) {
        r.has_track = true;
        r.track_deg = (float)d;
    }
    if (num(o, "baro_rate", d) || num(o, "geom_rate", d)) {
        r.has_vrate = true;
        r.vrate_fpm = (int32_t)std::lround(d);
    }

    if (const JsonValue* s = o.get("squawk"); s && s->is_string()) r.squawk = parse_squawk(s->str);
    if (const JsonValue* c = o.get("category"); c && c->is_string())
        r.emitter_cat = parse_category(c->str);
    if (const JsonValue* e = o.get("emergency"); e && e->is_string())
        r.emergency = parse_emergency(e->str);
    if (num(o, "messages", d) && d >= 0 && d < 4294967295.0) r.messages = (uint32_t)d;

    if (num(o, "seen", d) && d >= 0) r.seen_s = d;
    if (num(o, "seen_pos", d) && d >= 0) r.seen_pos_s = d;
    return true;
}

bool readsb_parse(const std::string& body, ReadsbResponse& out, std::string* err)
{
    out = ReadsbResponse {};
    JsonValue   doc;
    std::string jerr;
    if (!json_parse(body, doc, &jerr)) {
        if (err) *err = "malformed JSON: " + jerr;
        return false;
    }
    const JsonValue* list = doc.get("ac");
    if (!list) list = doc.get("aircraft");
    if (!list || !list->is_array()) {
        if (err)
            *err = doc.is_object() ? "no \"ac\" array in response" : "response is not an object";
        return false;
    }
    double now;
    // /v2 sends "now" in ms, aircraft.json in s.
    if (num(doc, "now", now)) out.now_s = now > 1e11 ? now / 1000.0 : now;

    out.aircraft.reserve(list->array.size());
    for (const JsonValue& item : list->array) {
        ReadsbAircraft r;
        if (parse_one(item, r))
            out.aircraft.push_back(r);
        else
            out.skipped++;
    }
    return true;
}

static uint64_t ago(uint64_t now_ms, double seconds)
{
    uint64_t d = (uint64_t)(seconds * 1000.0);
    return d < now_ms ? now_ms - d : 0;
}

bool readsb_apply(const ReadsbAircraft& r, uint64_t now_ms, uint64_t timeout_ms)
{
    if (r.seen_s * 1000.0 > (double)timeout_ms) return false; // already stale

    Aircraft* ac     = table_upsert(r.icao, now_ms);
    ac->last_seen_ms = ago(now_ms, r.seen_s);
    if (r.messages) ac->msgs_rx = r.messages;

    if (r.callsign[0]) memcpy(ac->callsign, r.callsign, sizeof(ac->callsign));
    if (r.has_alt) {
        ac->altitude_ft  = r.alt_ft;
        ac->has_altitude = true;
    }
    if (r.has_gs) {
        ac->groundspeed_kt = r.gs_kt;
        ac->has_speed      = true;
    }
    if (r.has_track) {
        ac->heading_deg = r.track_deg;
        ac->has_heading = true;
    }
    if (r.has_vrate) {
        ac->vert_rate_fpm = r.vrate_fpm;
        ac->has_vert_rate = true;
    }
    if (r.squawk) ac->squawk = r.squawk;
    if (r.emitter_cat) ac->emitter_cat = r.emitter_cat;
    ac->emergency_state = r.emergency; // provider reports "none" when it clears

    if (r.has_pos) {
        uint64_t pos_ms = r.seen_pos_s >= 0 ? ago(now_ms, r.seen_pos_s) : now_ms;
        bool     moved  = !ac->position_valid || ac->lat != r.lat || ac->lon != r.lon;
        if (pos_ms >= ac->last_position_ms) { // never step back to an older fix
            if (moved) {
                ac->lat                   = r.lat;
                ac->lon                   = r.lon;
                ac->trail[ac->trail_head] = {r.lat, r.lon};
                ac->trail_head            = (ac->trail_head + 1) % TRAIL_MAX;
                if (ac->trail_len < TRAIL_MAX) ac->trail_len++;
            }
            ac->position_valid   = true;
            ac->last_position_ms = pos_ms;
        }
    }
    return true;
}
