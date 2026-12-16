#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
extern uint32_t g_fakeMillis;
inline uint32_t millis() { return g_fakeMillis; }
inline uint32_t micros() { return g_fakeMillis * 1000; }
inline void delay(uint32_t) {}
struct FakeSerial {
  void printf(const char* f, ...) { va_list a; va_start(a, f); vfprintf(stderr, f, a); va_end(a); }
  void println(const char* s = "") { fprintf(stderr, "%s\n", s); }
  void print(const char* s) { fprintf(stderr, "%s", s); }
};
extern FakeSerial Serial;
struct FakeEsp { uint32_t getFreeHeap() { return 187432; } uint32_t getMinFreeHeap() { return 151208; } };
extern FakeEsp ESP;
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef unsigned UBaseType_t;
#define pdMS_TO_TICKS(x) (x)
#define pdTRUE 1
#define pdFALSE 0
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(x) (void)(x)
#define portEXIT_CRITICAL(x) (void)(x)
#include "freertos/event_groups.h"
