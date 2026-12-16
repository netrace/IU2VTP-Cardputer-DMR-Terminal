#pragma once

// Short user notices ("toasts"), postable from any task.

#include <Arduino.h>

void noticePost(const char* msg, uint32_t durationMs = 2500);
// Copies the active notice into out; returns false when none is active.
bool noticeActive(char* out, size_t outLen, bool* isError = nullptr);
void noticeError(const char* msg, uint32_t durationMs = 3000);
