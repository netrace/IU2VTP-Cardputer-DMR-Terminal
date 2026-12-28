#pragma once

#include <stdint.h>

// Milliseconds from sinceMs to nowMs, 0 when sinceMs is later.
//
// The loop samples millis() once per pass, but the same pass (or another
// task) can stamp an event with a newer millis(). A plain unsigned
// nowMs - sinceMs then wraps to ~4.29e9 and every timeout fires at once.
// The signed difference also stays correct across the 49 day wrap.
inline uint32_t elapsedMs(uint32_t nowMs, uint32_t sinceMs)
{
    const int32_t d = (int32_t)(nowMs - sinceMs);
    return d > 0 ? (uint32_t)d : 0;
}
