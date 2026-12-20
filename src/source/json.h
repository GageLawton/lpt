#pragma once
#include <string>
#include <utility>
#include <vector>

// Minimal JSON DOM: enough to read provider responses (readsb aircraft.json /
// /v2/point). Strict RFC 8259 syntax, UTF-8 in and out, nesting capped at 64.
struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type                                           type   = Type::Null;
    bool                                           b      = false;
    double                                         number = 0.0;
    std::string                                    str;
    std::vector<JsonValue>                         array;
    std::vector<std::pair<std::string, JsonValue>> object; // keys in document order

    bool is_null() const
    {
        return type == Type::Null;
    }
    bool is_number() const
    {
        return type == Type::Number;
    }
    bool is_string() const
    {
        return type == Type::String;
    }
    bool is_array() const
    {
        return type == Type::Array;
    }
    bool is_object() const
    {
        return type == Type::Object;
    }

    // Object member lookup (first match), or nullptr if absent / not an object.
    const JsonValue* get(const char* key) const;
};

// Parse text into out. On failure returns false and, if err is given, sets a
// message with the byte offset of the problem.
bool json_parse(const std::string& text, JsonValue& out, std::string* err = nullptr);
