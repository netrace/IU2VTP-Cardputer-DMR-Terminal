#include "tg_directory.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "settings.h"
#include "tg_directory_data.h"

static_assert(TG_DIRECTORY_COUNT <= TG_DIRECTORY_MAX, "raise TG_DIRECTORY_MAX");

uint16_t tgDirectoryCount() { return TG_DIRECTORY_COUNT; }

uint32_t tgDirectoryId(uint16_t index)
{
    return index < TG_DIRECTORY_COUNT ? TG_DIRECTORY[index].id : 0;
}

const char* tgDirectoryNameAt(uint16_t index)
{
    return index < TG_DIRECTORY_COUNT ? TG_DIRECTORY[index].name : "";
}

bool tgDirectoryIsPrivateAt(uint16_t index)
{
    return index < TG_DIRECTORY_COUNT && TG_DIRECTORY[index].privateCall;
}

static const TgDirectoryEntry* findEntry(uint32_t tg)
{
    int lo = 0, hi = TG_DIRECTORY_COUNT - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const uint32_t id = TG_DIRECTORY[mid].id;
        if (id == tg) return &TG_DIRECTORY[mid];
        if (id < tg) lo = mid + 1;
        else hi = mid - 1;
    }
    return nullptr;
}

const char* tgDirectoryName(uint32_t tg)
{
    const TgDirectoryEntry* e = findEntry(tg);
    return e ? e->name : "";
}

bool tgDirectoryIsPrivate(uint32_t tg)
{
    const TgDirectoryEntry* e = findEntry(tg);
    return e && e->privateCall;
}

const char* tgDisplayName(uint32_t tg)
{
    const char* own = favoriteName(tg);
    return own[0] ? own : tgDirectoryName(tg);
}

// Match quality of a name for a text query: 0 name starts with it, 1 a word
// starts with it, 2 contains it anywhere, 3 no match.
static int nameRank(const char* rawName, const char* q)
{
    // Ignore dots so "ari" finds "A.R.I." and "cisar" finds "C.I.S.A.R.".
    char name[40];
    size_t len = 0;
    for (const char* p = rawName; *p && len + 1 < sizeof(name); ++p)
        if (*p != '.') name[len++] = *p;
    name[len] = 0;

    const size_t n = strlen(q);
    int best = 3;
    for (const char* p = name; *p; ++p) {
        size_t i = 0;
        while (i < n && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)q[i])) ++i;
        if (i < n) continue;
        if (p == name) return 0;
        const char prev = p[-1];
        const int r = (prev == ' ' || prev == '-' || prev == '(' || prev == '/') ? 1 : 2;
        if (r < best) best = r;
    }
    return best;
}

uint16_t tgDirectorySearch(const char* query, uint16_t* out, uint16_t max)
{
    while (*query == ' ') ++query;
    if (!*query) {
        uint16_t n = 0;
        for (uint16_t i = 0; i < TG_DIRECTORY_COUNT && n < max; ++i) out[n++] = i;
        return n;
    }

    bool digits = true;
    for (const char* p = query; *p; ++p)
        if (!isdigit((unsigned char)*p)) digits = false;
    const size_t qlen = strlen(query);

    // Rank every entry once, then emit the best ranks first (ID order inside
    // a rank). Rank -1 is an ID prefix match for numeric queries.
    static int8_t rank[TG_DIRECTORY_COUNT];
    char idText[12];
    for (uint16_t i = 0; i < TG_DIRECTORY_COUNT; ++i) {
        const TgDirectoryEntry& e = TG_DIRECTORY[i];
        int r = nameRank(e.name, query);
        if (digits) {
            snprintf(idText, sizeof(idText), "%lu", (unsigned long)e.id);
            if (strncmp(idText, query, qlen) == 0) r = -1;
        }
        rank[i] = (int8_t)r;
    }
    uint16_t n = 0;
    for (int r = -1; r <= 2; ++r)
        for (uint16_t i = 0; i < TG_DIRECTORY_COUNT && n < max; ++i)
            if (rank[i] == r) out[n++] = i;
    return n;
}
