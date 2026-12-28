#pragma once

// Pure helpers of the over the air update (ota_update.cpp): version tags,
// GitHub URLs, the published .sha256 file. Header only, no allocation, so
// the host test (tools/ota_logic_test.cpp) runs the same code.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace ota {

struct Version {
    int major = 0, minor = 0, patch = 0;
};

// "1.7.0" or "v1.7.0". Anything else (pre-release suffixes, missing parts,
// huge numbers) is rejected: only plain releases are installed.
inline bool parseVersion(const char* s, Version& v)
{
    if (!s) return false;
    if (*s == 'v' || *s == 'V') ++s;
    int parts[3];
    for (int i = 0; i < 3; ++i) {
        if (*s < '0' || *s > '9') return false;
        int n = 0, digits = 0;
        while (*s >= '0' && *s <= '9') {
            if (++digits > 4) return false;
            n = n * 10 + (*s++ - '0');
        }
        parts[i] = n;
        if (i < 2) {
            if (*s != '.') return false;
            ++s;
        }
    }
    if (*s) return false;
    v.major = parts[0];
    v.minor = parts[1];
    v.patch = parts[2];
    return true;
}

inline int compare(const Version& a, const Version& b)
{
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    return 0;
}

// True when tag names a plain release newer than the running version.
inline bool isNewer(const char* tag, const char* running)
{
    Version t, r;
    return parseVersion(tag, t) && parseVersion(running, r) && compare(t, r) > 0;
}

// GitHub answers /releases/latest with a redirect to .../releases/tag/<tag>.
// Extracts <tag>, allowing only characters a release tag here can have.
inline bool tagFromReleaseUrl(const char* url, char* tag, size_t cap)
{
    if (!url || !cap) return false;
    const char* p = strstr(url, "/releases/tag/");
    if (!p) return false;
    p += strlen("/releases/tag/");
    size_t n = 0;
    while (*p && *p != '?' && *p != '#' && *p != '/') {
        const char c = *p++;
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        c == '.' || c == '-' || c == '_';
        if (!ok || n + 1 >= cap) return false;
        tag[n++] = c;
    }
    tag[n] = 0;
    return n > 0;
}

// Asset names follow the CI: <prefix>v<version>.bin and .bin.sha256.
inline bool assetUrl(char* out, size_t cap, const char* repo, const char* tag, const char* prefix,
                     const char* suffix)
{
    const int n = snprintf(out, cap, "https://github.com/%s/releases/download/%s/%s%s%s", repo, tag,
                           prefix, tag, suffix);
    return n > 0 && (size_t)n < cap;
}

inline int hexNibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// "<64 hex>  <file name>" as written by sha256sum.
inline bool parseSha256File(const char* text, uint8_t out[32])
{
    if (!text) return false;
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') ++text;
    for (int i = 0; i < 32; ++i) {
        const int hi = hexNibble(text[2 * i]);
        const int lo = hi < 0 ? -1 : hexNibble(text[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)(hi << 4 | lo);
    }
    const char end = text[64];
    return end == 0 || end == ' ' || end == '\t' || end == '\r' || end == '\n';
}

} // namespace ota
