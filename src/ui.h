#pragma once

#include <Arduino.h>

// UI task entry points (run from the Arduino loop task).
void uiBegin();
void uiBootRoute();
void uiService(uint32_t nowMs);
