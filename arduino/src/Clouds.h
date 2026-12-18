#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include "Config.h"

// K7 Controller Plus — passing clouds.
//
// During the bright part of the day (scheduled output at least half of the
// day's peak), short random dips in brightness are sent to the lamp, like a
// cloud crossing the sun. Each cloud fades in and out smoothly over 40–150 s.
// The scheduled output is restored at the end of every cloud.
//
// Clouds pause during Feed, Maintenance, manual mode, the lunar window and
// while the controller clock is unknown. Other output paths (Smooth Ramp,
// hourly follower, pushes) apply the current cloud dimming too, so they never
// cancel a cloud half-way.

struct CloudsConfig {
    bool enabled   = false;
    int  depth     = 30;   // max dimming of a cloud, % (10-70)
    int  frequency = 2;    // 1 = rare (~45 min apart), 2 = normal (~20 min), 3 = frequent (~8 min)
};

extern CloudsConfig gCloudsConfig;

void loadCloudsConfig();
void saveCloudsConfig();
void applyCloudsDoc(JsonVariantConst src);
void buildCloudsDoc(JsonDocument& doc);

// Multiply channels by the current cloud factor (no-op when no cloud is passing).
void applyCloudDimming(uint8_t ch[K7_CHANNELS]);

// True while a cloud is passing (the cloud task is sending every 2 s).
bool cloudPassing();

// Start the background cloud task (call once at startup, after effects).
void startCloudTask();
