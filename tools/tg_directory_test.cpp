// Host test for the built in talkgroup directory (src/tg_directory.cpp).
#include <Arduino.h>
#include <cstdio>
#include <cstring>

#include "settings.h"
#include "tg_directory.h"

uint32_t g_fakeMillis = 0;
FakeSerial Serial;
FakeEsp ESP;
EventBits_t xEventGroupGetBits(EventGroupHandle_t) { return 0; }

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); ++failures; } } while (0)

static uint16_t r[TG_DIRECTORY_MAX];

static uint32_t first(const char* q)
{
    return tgDirectorySearch(q, r, TG_DIRECTORY_MAX) ? tgDirectoryId(r[0]) : 0;
}

int main()
{
    CHECK(tgDirectoryCount() > 1000, "directory too small: %u", tgDirectoryCount());
    for (uint16_t i = 1; i < tgDirectoryCount(); ++i)
        CHECK(tgDirectoryId(i - 1) < tgDirectoryId(i), "not sorted at %u", i);
    for (uint16_t i = 0; i < tgDirectoryCount(); ++i)
        for (const char* p = tgDirectoryNameAt(i); *p; ++p)
            CHECK(*p >= 32 && *p <= 126, "non ASCII name at %u", i);

    CHECK(strcmp(tgDirectoryName(222), "Italia") == 0, "222 -> %s", tgDirectoryName(222));
    CHECK(strcmp(tgDirectoryName(91), "World-wide") == 0, "91 -> %s", tgDirectoryName(91));
    CHECK(tgDirectoryName(12345678)[0] == 0, "unknown TG should be empty");

    // Parrot echo test: 9990 is a private call, 310997 the US group parrot.
    CHECK(tgDirectoryIsPrivate(9990), "9990 must be a private call service");
    CHECK(strstr(tgDirectoryName(9990), "Parrot") != nullptr, "9990 -> %s", tgDirectoryName(9990));
    CHECK(!tgDirectoryIsPrivate(222), "222 is a group");
    CHECK(!tgDirectoryIsPrivate(310997), "310997 is a group parrot");
    CHECK(first("parrot") == 9990, "parrot -> %lu", (unsigned long)first("parrot"));

    CHECK(first("lomb") == 22221, "lomb -> %lu", (unsigned long)first("lomb"));
    CHECK(first("LOMB") == 22221, "search must ignore case");
    CHECK(first("ital") == 222, "ital -> %lu", (unsigned long)first("ital"));
    CHECK(first("2222") == 22221, "2222 -> %lu", (unsigned long)first("2222"));
    CHECK(first("cisar") == 22287, "cisar -> %lu", (unsigned long)first("cisar"));
    CHECK(tgDirectorySearch("", r, TG_DIRECTORY_MAX) == tgDirectoryCount(), "empty query lists all");
    CHECK(tgDirectorySearch("zzzzzz", r, TG_DIRECTORY_MAX) == 0, "nonsense finds nothing");

    // Favorite labels win over directory names.
    settingsLoad();
    CHECK(strcmp(tgDisplayName(22221), "Lombardia") == 0, "directory name for favorite without label");
    const int idx = favoriteFind(22221);
    CHECK(idx >= 0, "22221 should be a starter favorite");
    favoriteRename((uint8_t)idx, "Casa");
    CHECK(strcmp(tgDisplayName(22221), "Casa") == 0, "own label must win");

    if (failures) return 1;
    std::printf("TG directory OK (%u talkgroups)\n", tgDirectoryCount());
    return 0;
}
