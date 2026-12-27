#pragma once

// Minimal reader for the small, flat JSON objects the web page sends:
//
//   {"key": "string" | integer | true | false | null, ...}
//
// Nested objects, arrays, fractions and exponents are rejected. Strings
// accept the usual escapes and \u00XX..\u007F (ASCII only, which is all the
// device font and the settings can hold). Header only, no allocation, so the
// host test (tools/web_json_test.cpp) runs the same code as the firmware.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace mjson {

enum class Type : uint8_t { NONE, STRING, NUMBER, BOOL, NUL };

struct Value {
    Type type = Type::NONE;
    char str[72] = "";
    bool tooLong = false;   // string did not fit in str
    long num = 0;
    bool b = false;
};

namespace detail {

inline const char* skipWs(const char* p, const char* e)
{
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    return p;
}

inline int hexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// p points at the opening quote. Copies at most cap - 1 bytes into out
// (out may be null to skip). Returns the position after the closing quote,
// or null when malformed.
inline const char* parseString(const char* p, const char* e, char* out, size_t cap, bool* tooLong)
{
    if (p >= e || *p != '"') return nullptr;
    ++p;
    size_t n = 0;
    if (tooLong) *tooLong = false;
    while (p < e) {
        char c = *p++;
        if (c == '"') {
            if (out && cap) out[n < cap ? n : cap - 1] = 0;
            return p;
        }
        if ((unsigned char)c < 0x20) return nullptr;
        if (c == '\\') {
            if (p >= e) return nullptr;
            const char x = *p++;
            switch (x) {
                case '"': case '\\': case '/': c = x; break;
                case 'b': c = '\b'; break;
                case 'f': c = '\f'; break;
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                case 'u': {
                    if (e - p < 4) return nullptr;
                    int v = 0;
                    for (int i = 0; i < 4; ++i) {
                        const int d = hexDigit(p[i]);
                        if (d < 0) return nullptr;
                        v = v * 16 + d;
                    }
                    p += 4;
                    if (v == 0 || v > 0x7F) return nullptr;   // ASCII only
                    c = (char)v;
                    break;
                }
                default: return nullptr;
            }
        }
        if (out && cap) {
            if (n + 1 < cap) out[n++] = c;
            else if (tooLong) *tooLong = true;
        }
    }
    return nullptr;
}

// Parses one value. Returns the position after it, or null when malformed.
inline const char* parseValue(const char* p, const char* e, Value* v)
{
    if (p >= e) return nullptr;
    Value tmp;
    Value& out = v ? *v : tmp;
    out = Value();
    if (*p == '"') {
        out.type = Type::STRING;
        return parseString(p, e, out.str, sizeof(out.str), &out.tooLong);
    }
    if (*p == '-' || (*p >= '0' && *p <= '9')) {
        const bool neg = *p == '-';
        if (neg) ++p;
        int digits = 0;
        long n = 0;
        while (p < e && *p >= '0' && *p <= '9') {
            if (++digits > 10) return nullptr;   // fits in 32 bit and more
            n = n * 10 + (*p++ - '0');
        }
        if (!digits) return nullptr;
        if (p < e && (*p == '.' || *p == 'e' || *p == 'E')) return nullptr;
        out.type = Type::NUMBER;
        out.num = neg ? -n : n;
        return p;
    }
    if (e - p >= 4 && !memcmp(p, "true", 4)) { out.type = Type::BOOL; out.b = true; return p + 4; }
    if (e - p >= 5 && !memcmp(p, "false", 5)) { out.type = Type::BOOL; out.b = false; return p + 5; }
    if (e - p >= 4 && !memcmp(p, "null", 4)) { out.type = Type::NUL; return p + 4; }
    return nullptr;
}

// Walks the object. When key is given, stores its value in v. Returns false
// when the text is not a well formed flat object (or has duplicate keys).
inline bool walk(const char* body, size_t len, const char* key, Value* v, bool* found)
{
    const char* p = body;
    const char* e = body + len;
    if (found) *found = false;
    p = skipWs(p, e);
    if (p >= e || *p++ != '{') return false;
    p = skipWs(p, e);
    if (p < e && *p == '}') return skipWs(p + 1, e) == e;

    char seen[16][24];
    int nSeen = 0;
    for (;;) {
        char k[24];
        bool kLong = false;
        p = parseString(skipWs(p, e), e, k, sizeof(k), &kLong);
        if (!p || kLong) return false;
        for (int i = 0; i < nSeen; ++i)
            if (!strcmp(seen[i], k)) return false;
        if (nSeen >= 16) return false;
        memcpy(seen[nSeen++], k, sizeof(k));

        p = skipWs(p, e);
        if (p >= e || *p++ != ':') return false;
        const bool match = key && !strcmp(k, key);
        p = parseValue(skipWs(p, e), e, match ? v : nullptr);
        if (!p) return false;
        if (match && found) *found = true;

        p = skipWs(p, e);
        if (p >= e) return false;
        if (*p == ',') { ++p; continue; }
        if (*p == '}') return skipWs(p + 1, e) == e;
        return false;
    }
}

} // namespace detail

// True when body is a well formed flat object.
inline bool valid(const char* body, size_t len)
{
    return detail::walk(body, len, nullptr, nullptr, nullptr);
}

// Looks up key; false when missing or when the object is malformed.
inline bool get(const char* body, size_t len, const char* key, Value& v)
{
    bool found = false;
    return detail::walk(body, len, key, &v, &found) && found;
}

// Printable ASCII only (what the device font and NVS fields hold).
inline bool printable(const char* s)
{
    for (; *s; ++s)
        if ((unsigned char)*s < 0x20 || (unsigned char)*s > 0x7E) return false;
    return true;
}

} // namespace mjson
