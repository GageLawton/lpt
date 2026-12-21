#include "json.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

const JsonValue* JsonValue::get(const char* key) const
{
    if (type != Type::Object) return nullptr;
    for (const auto& kv : object)
        if (kv.first == key) return &kv.second;
    return nullptr;
}

namespace
{

const int MAX_DEPTH = 64;

struct Parser {
    const char* p;
    const char* begin;
    const char* end;
    std::string err;

    bool fail(const char* msg)
    {
        if (err.empty()) {
            char buf[96];
            snprintf(buf, sizeof(buf), "%s at offset %ld", msg, (long)(p - begin));
            err = buf;
        }
        return false;
    }

    void skip_ws()
    {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    }

    bool literal(const char* word)
    {
        size_t n = strlen(word);
        if ((size_t)(end - p) < n || memcmp(p, word, n) != 0) return fail("invalid literal");
        p += n;
        return true;
    }

    static void put_utf8(std::string& s, unsigned cp)
    {
        if (cp < 0x80) {
            s += (char)cp;
        } else if (cp < 0x800) {
            s += (char)(0xC0 | (cp >> 6));
            s += (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            s += (char)(0xE0 | (cp >> 12));
            s += (char)(0x80 | ((cp >> 6) & 0x3F));
            s += (char)(0x80 | (cp & 0x3F));
        } else {
            s += (char)(0xF0 | (cp >> 18));
            s += (char)(0x80 | ((cp >> 12) & 0x3F));
            s += (char)(0x80 | ((cp >> 6) & 0x3F));
            s += (char)(0x80 | (cp & 0x3F));
        }
    }

    bool hex4(unsigned& out)
    {
        if (end - p < 4) return fail("truncated \\u escape");
        out = 0;
        for (int i = 0; i < 4; i++) {
            char     c = *p++;
            unsigned v;
            if (c >= '0' && c <= '9')
                v = (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f')
                v = (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                v = (unsigned)(c - 'A' + 10);
            else
                return fail("bad hex digit in \\u escape");
            out = (out << 4) | v;
        }
        return true;
    }

    bool string(std::string& out)
    {
        p++; // opening quote
        while (true) {
            if (p >= end) return fail("unterminated string");
            unsigned char c = (unsigned char)*p++;
            if (c == '"') return true;
            if (c < 0x20) return fail("control character in string");
            if (c != '\\') {
                out += (char)c;
                continue;
            }
            if (p >= end) return fail("unterminated escape");
            char e = *p++;
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                unsigned cp;
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    unsigned lo;
                    if (end - p < 2 || p[0] != '\\' || p[1] != 'u')
                        return fail("unpaired surrogate");
                    p += 2;
                    if (!hex4(lo)) return false;
                    if (lo < 0xDC00 || lo > 0xDFFF) return fail("bad low surrogate");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    return fail("unpaired surrogate");
                }
                put_utf8(out, cp);
                break;
            }
            default: return fail("invalid escape");
            }
        }
    }

    bool number(double& out)
    {
        const char* s = p;
        if (p < end && *p == '-') p++;
        if (p >= end) return fail("invalid number");
        if (*p == '0') {
            p++;
        } else if (*p >= '1' && *p <= '9') {
            while (p < end && *p >= '0' && *p <= '9') p++;
        } else {
            return fail("invalid number");
        }
        if (p < end && *p == '.') {
            p++;
            if (p >= end || *p < '0' || *p > '9') return fail("invalid number");
            while (p < end && *p >= '0' && *p <= '9') p++;
        }
        if (p < end && (*p == 'e' || *p == 'E')) {
            p++;
            if (p < end && (*p == '+' || *p == '-')) p++;
            if (p >= end || *p < '0' || *p > '9') return fail("invalid number");
            while (p < end && *p >= '0' && *p <= '9') p++;
        }
        // strtod needs a terminated buffer; numbers are short.
        std::string tmp(s, (size_t)(p - s));
        out = strtod(tmp.c_str(), nullptr);
        return true;
    }

    bool value(JsonValue& v, int depth)
    {
        if (depth > MAX_DEPTH) return fail("nesting too deep");
        skip_ws();
        if (p >= end) return fail("unexpected end of input");
        switch (*p) {
        case '{': {
            v.type = JsonValue::Type::Object;
            p++;
            skip_ws();
            if (p < end && *p == '}') {
                p++;
                return true;
            }
            while (true) {
                skip_ws();
                if (p >= end || *p != '"') return fail("expected object key");
                std::string key;
                if (!string(key)) return false;
                skip_ws();
                if (p >= end || *p != ':') return fail("expected ':'");
                p++;
                v.object.emplace_back(std::move(key), JsonValue {});
                if (!value(v.object.back().second, depth + 1)) return false;
                skip_ws();
                if (p < end && *p == ',') {
                    p++;
                    continue;
                }
                if (p < end && *p == '}') {
                    p++;
                    return true;
                }
                return fail("expected ',' or '}'");
            }
        }
        case '[': {
            v.type = JsonValue::Type::Array;
            p++;
            skip_ws();
            if (p < end && *p == ']') {
                p++;
                return true;
            }
            while (true) {
                v.array.emplace_back();
                if (!value(v.array.back(), depth + 1)) return false;
                skip_ws();
                if (p < end && *p == ',') {
                    p++;
                    continue;
                }
                if (p < end && *p == ']') {
                    p++;
                    return true;
                }
                return fail("expected ',' or ']'");
            }
        }
        case '"': v.type = JsonValue::Type::String; return string(v.str);
        case 't':
            v.type = JsonValue::Type::Bool;
            v.b    = true;
            return literal("true");
        case 'f':
            v.type = JsonValue::Type::Bool;
            v.b    = false;
            return literal("false");
        case 'n': v.type = JsonValue::Type::Null; return literal("null");
        default: v.type = JsonValue::Type::Number; return number(v.number);
        }
    }
};

} // namespace

bool json_parse(const std::string& text, JsonValue& out, std::string* err)
{
    Parser ps {text.data(), text.data(), text.data() + text.size(), {}};
    out     = JsonValue {};
    bool ok = ps.value(out, 0);
    if (ok) {
        ps.skip_ws();
        if (ps.p != ps.end) ok = ps.fail("trailing data");
    }
    if (!ok) {
        out = JsonValue {};
        if (err) *err = ps.err;
    }
    return ok;
}
