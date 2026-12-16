#include "notice.h"

#include <string.h>

namespace {
portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
char s_text[48] = "";
uint32_t s_untilMs = 0;
bool s_error = false;

void post(const char* msg, uint32_t durationMs, bool error)
{
    const uint32_t until = millis() + durationMs;
    portENTER_CRITICAL(&s_mux);
    strncpy(s_text, msg ? msg : "", sizeof(s_text) - 1);
    s_text[sizeof(s_text) - 1] = 0;
    s_untilMs = until;
    s_error = error;
    portEXIT_CRITICAL(&s_mux);
}
} // namespace

void noticePost(const char* msg, uint32_t durationMs) { post(msg, durationMs, false); }
void noticeError(const char* msg, uint32_t durationMs) { post(msg, durationMs, true); }

bool noticeActive(char* out, size_t outLen, bool* isError)
{
    const uint32_t now = millis();
    bool active;
    portENTER_CRITICAL(&s_mux);
    active = s_text[0] && (int32_t)(s_untilMs - now) > 0;
    if (active) {
        strncpy(out, s_text, outLen - 1);
        out[outLen - 1] = 0;
        if (isError) *isError = s_error;
    }
    portEXIT_CRITICAL(&s_mux);
    return active;
}
