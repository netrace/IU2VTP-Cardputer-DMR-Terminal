// Host test for src/ota_logic.h: release tags, versions, GitHub URLs and the
// published .sha256 file used by the over the air update.
// Build: g++ -std=c++17 -Wall -Isrc tools/ota_logic_test.cpp -o /tmp/ota_logic_test

#include <cstdio>
#include <cstring>

#include "ota_logic.h"

static int g_fail = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) {                                                 \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                               \
        }                                                           \
    } while (0)

int main()
{
    ota::Version v;
    CHECK(ota::parseVersion("1.7.0", v) && v.major == 1 && v.minor == 7 && v.patch == 0);
    CHECK(ota::parseVersion("v12.0.3", v) && v.major == 12 && v.patch == 3);
    CHECK(!ota::parseVersion("1.7", v));
    CHECK(!ota::parseVersion("1.7.0-beta", v));    // pre-releases never auto install
    CHECK(!ota::parseVersion("1.7.0.1", v));
    CHECK(!ota::parseVersion("v1..0", v));
    CHECK(!ota::parseVersion("", v));
    CHECK(!ota::parseVersion(nullptr, v));
    CHECK(!ota::parseVersion("99999.0.0", v));

    CHECK(ota::isNewer("v1.8.0", "1.7.0"));
    CHECK(ota::isNewer("v1.7.1", "1.7.0"));
    CHECK(ota::isNewer("v2.0.0", "1.9.9"));
    CHECK(ota::isNewer("v1.10.0", "1.9.0"));       // numeric, not text order
    CHECK(!ota::isNewer("v1.7.0", "1.7.0"));
    CHECK(!ota::isNewer("v1.6.9", "1.7.0"));       // never downgrade
    CHECK(!ota::isNewer("v1.8.0-rc1", "1.7.0"));
    CHECK(!ota::isNewer("garbage", "1.7.0"));

    char tag[16];
    CHECK(ota::tagFromReleaseUrl(
              "https://github.com/netrace/IU2VTP-Cardputer-DMR-Terminal/releases/tag/v1.8.0", tag,
              sizeof(tag)) &&
          !std::strcmp(tag, "v1.8.0"));
    CHECK(ota::tagFromReleaseUrl("https://github.com/o/r/releases/tag/v1.8.0?x=1", tag, sizeof(tag)) &&
          !std::strcmp(tag, "v1.8.0"));
    CHECK(!ota::tagFromReleaseUrl("https://github.com/o/r/releases", tag, sizeof(tag)));
    CHECK(!ota::tagFromReleaseUrl("https://github.com/o/r/releases/tag/", tag, sizeof(tag)));
    CHECK(!ota::tagFromReleaseUrl("https://github.com/o/r/releases/tag/v1%2F..", tag, sizeof(tag)));
    CHECK(!ota::tagFromReleaseUrl("https://github.com/o/r/releases/tag/v1.8.0-very-long-tag-name", tag,
                                  sizeof(tag)));

    char url[192];
    CHECK(ota::assetUrl(url, sizeof(url), "netrace/IU2VTP-Cardputer-DMR-Terminal", "v1.8.0",
                        "IU2VTP_Cardputer_DMR_Terminal_", ".bin"));
    CHECK(!std::strcmp(url, "https://github.com/netrace/IU2VTP-Cardputer-DMR-Terminal/releases/download/"
                            "v1.8.0/IU2VTP_Cardputer_DMR_Terminal_v1.8.0.bin"));
    char small[32];
    CHECK(!ota::assetUrl(small, sizeof(small), "o/r", "v1.8.0", "p_", ".bin"));

    uint8_t sha[32];
    const char* line =
        "3864b908b4f0f6b4655406a1bbc47609ad0cf58efa84d6387e8be6d8eeac3c09  "
        "IU2VTP_Cardputer_DMR_Terminal_v1.7.0.bin\n";
    CHECK(ota::parseSha256File(line, sha) && sha[0] == 0x38 && sha[31] == 0x09);
    CHECK(ota::parseSha256File("3864B908B4F0F6B4655406A1BBC47609AD0CF58EFA84D6387E8BE6D8EEAC3C09", sha));
    CHECK(!ota::parseSha256File("3864b908", sha));
    CHECK(!ota::parseSha256File("zz64b908b4f0f6b4655406a1bbc47609ad0cf58efa84d6387e8be6d8eeac3c09", sha));
    CHECK(!ota::parseSha256File("3864b908b4f0f6b4655406a1bbc47609ad0cf58efa84d6387e8be6d8eeac3c0900", sha));
    CHECK(!ota::parseSha256File("<html>Not Found</html>", sha));

    if (g_fail) {
        std::printf("ota_logic_test: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("ota_logic_test: all checks passed\n");
    return 0;
}
