#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

// K7 Controller Plus — controller name and lamp refresh.
//
// Name: a label for this controller ("Left", "Right"…) shown in the page
// title, the header, the /update page and the Pi gateway.
//
// Refresh: the lamp sometimes keeps showing an old output even though the
// controller believes it sent the new one (lost command, lamp WiFi hiccup),
// and the controller only sends again when the target changes — which never
// happens during a long plateau or at night. Every few minutes the controller
// therefore sends the current target again. Sending the same values again does
// not change what the lamp shows when it is already right.

struct PlusConfig {
    char name[33]      = "";
    bool refresh       = true;
    int  refreshMins   = 5;     // 1-60
};

extern PlusConfig gPlusConfig;
extern volatile uint32_t gPlusLastPreviewMs;   // set by queuePreview()

void loadPlusConfig();
void savePlusConfig();
void applyPlusConfigDoc(JsonVariantConst src);
void buildPlusConfigDoc(JsonDocument& doc);

// Background task that re-sends the current output every refreshMins.
void startLampRefreshTask();
