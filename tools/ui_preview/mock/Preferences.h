#pragma once
#include <Arduino.h>
struct Preferences {
  bool begin(const char*, bool) { return true; } void end() {}
  void putUChar(const char*, uint8_t) {} void putUInt(const char*, uint32_t) {} void putBool(const char*, bool) {}
  void putBytes(const char*, const void*, size_t) {}
  void putChar(const char*, int8_t) {}
  int8_t getChar(const char*, int8_t d) { return d; }
  uint8_t getUChar(const char*, uint8_t d) { return d; } uint32_t getUInt(const char*, uint32_t d) { return d; }
  bool getBool(const char*, bool d) { return d; } size_t getBytes(const char*, void*, size_t) { return 0; }
};
