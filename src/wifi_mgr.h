#pragma once

// Non blocking Wi-Fi station manager, driven from the UI task.
// Link state is published to the system event group (EV_WIFI_UP) from the
// Wi-Fi event callback, so the net task reacts without polling.

#include <Arduino.h>

#include "app_config.h"

enum class WifiConnectPhase : uint8_t { IDLE, CONNECTING, CONNECTED, FAILED };

struct WifiScanEntry {
    char ssid[33];
    int8_t rssi;
    bool open;
};

void wifiMgrBegin();
void wifiMgrService(uint32_t nowMs, bool allowAutoReconnect);

bool wifiConfigured();
bool wifiConnected();
int wifiRssi();
uint32_t wifiLocalIp();

void wifiConnectSaved();            // starts an attempt with the saved credentials
WifiConnectPhase wifiConnectPhase();
uint32_t wifiConnectElapsedMs();
void wifiConnectCancel();
void wifiForget();

void wifiScanStart();
bool wifiScanRunning();
uint8_t wifiScanCount();
const WifiScanEntry& wifiScanEntry(uint8_t index);
