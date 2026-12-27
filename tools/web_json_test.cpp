// Host test for src/mini_json.h, the parser behind the web settings API.
// Build: g++ -std=c++17 -Wall -Isrc tools/web_json_test.cpp -o /tmp/web_json_test

#include <cstdio>
#include <cstring>

#include "mini_json.h"

static int g_fail = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) {                                                 \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                               \
        }                                                           \
    } while (0)

static bool get(const char* s, const char* k, mjson::Value& v)
{
    return mjson::get(s, std::strlen(s), k, v);
}
static bool valid(const char* s) { return mjson::valid(s, std::strlen(s)); }

int main()
{
    mjson::Value v;

    // A typical save request.
    const char* save =
        "{\"index\":-1,\"name\":\"BrandMeister\",\"host\":\"2222.master.brandmeister.network\","
        "\"port\":62031,\"id\":2220001,\"password\":\"p*ss`w~rd\\\"\\\\x\"}";
    CHECK(valid(save));
    CHECK(get(save, "index", v) && v.type == mjson::Type::NUMBER && v.num == -1);
    CHECK(get(save, "name", v) && v.type == mjson::Type::STRING && !std::strcmp(v.str, "BrandMeister"));
    CHECK(get(save, "port", v) && v.num == 62031);
    CHECK(get(save, "id", v) && v.num == 2220001);
    CHECK(get(save, "password", v) && !std::strcmp(v.str, "p*ss`w~rd\"\\x"));
    CHECK(!get(save, "missing", v));

    // Whitespace, booleans, null, empty object.
    CHECK(valid(" { \"a\" : true , \"b\":false,\"c\":null } "));
    CHECK(get("{\"a\":true}", "a", v) && v.type == mjson::Type::BOOL && v.b);
    CHECK(get("{\"a\":null}", "a", v) && v.type == mjson::Type::NUL);
    CHECK(valid("{}"));

    // Escapes: \u ASCII only.
    CHECK(get("{\"s\":\"\\u0041\\/\\t\"}", "s", v) && !std::strcmp(v.str, "A/\t"));
    CHECK(!valid("{\"s\":\"\\u00e8\"}"));    // non ASCII
    CHECK(!valid("{\"s\":\"\\u0000\"}"));    // NUL
    CHECK(!valid("{\"s\":\"\\q\"}"));        // bad escape
    CHECK(!valid("{\"s\":\"a\nb\"}"));       // raw control character

    // Values must not be mistaken for keys.
    const char* tricky = "{\"name\":\"\\\"host\\\":\\\"evil\",\"host\":\"good\"}";
    CHECK(get(tricky, "host", v) && !std::strcmp(v.str, "good"));

    // Rejected shapes.
    CHECK(!valid(""));
    CHECK(!valid("[]"));
    CHECK(!valid("{\"a\":[1]}"));
    CHECK(!valid("{\"a\":{\"b\":1}}"));
    CHECK(!valid("{\"a\":1.5}"));
    CHECK(!valid("{\"a\":1e3}"));
    CHECK(!valid("{\"a\":12345678901}"));   // more than 10 digits
    CHECK(!valid("{\"a\":1,}"));
    CHECK(!valid("{\"a\":1} x"));
    CHECK(!valid("{\"a\":1,\"a\":2}"));     // duplicate key
    CHECK(!valid("{\"a\":tru}"));
    CHECK(!valid("{\"a\":\"open"));
    CHECK(!valid("{a:1}"));

    // Long strings are flagged, not silently cut.
    char big[200];
    std::snprintf(big, sizeof(big), "{\"h\":\"%s\"}",
                  "0123456789012345678901234567890123456789012345678901234567890123456789012345");
    CHECK(get(big, "h", v) && v.tooLong);
    CHECK(get("{\"h\":\"short\"}", "h", v) && !v.tooLong);

    CHECK(mjson::printable("abc ~*`"));
    CHECK(!mjson::printable("a\tb"));

    if (g_fail) {
        std::printf("web_json_test: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("web_json_test: all checks passed\n");
    return 0;
}
