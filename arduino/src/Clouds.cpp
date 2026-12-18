#include "Clouds.h"
#include "Effects.h"
#include "Storage.h"
#include <atomic>
#include <math.h>
#include <esp_random.h>

CloudsConfig gCloudsConfig;

namespace {

constexpr uint32_t TICK_MS          = 2000;   // update rate while a cloud passes
constexpr uint32_t IDLE_TICK_MS     = 5000;   // check rate between clouds
constexpr int      MIN_CLOUD_SEC    = 40;
constexpr int      MAX_CLOUD_SEC    = 150;
constexpr int      MIN_GAP_SEC      = 120;
constexpr int      DAYLIGHT_PERCENT = 50;     // clouds only above this share of the day's peak

// 1000 = no dimming. Read by every output path through applyCloudDimming().
std::atomic<int> sFactorPermille{1000};
std::atomic<bool> sCloudActive{false};
std::atomic<long> sNextCloudAt{0};            // unix time of the next cloud, 0 = not scheduled

bool clockSane(time_t now) { return now > 1700000000; }

float random01() { return (esp_random() & 0xFFFFFF) / 16777216.0f; }

int meanGapSeconds() {
    switch (gCloudsConfig.frequency) {
        case 1:  return 45 * 60;
        case 3:  return 8 * 60;
        default: return 20 * 60;
    }
}

// Exponentially distributed gap, so clouds arrive irregularly.
long nextGapSeconds() {
    float u = max(1e-4f, random01());
    long gap = (long)(-logf(u) * meanGapSeconds());
    return max((long)MIN_GAP_SEC, min(gap, (long)meanGapSeconds() * 4));
}

int rowTotal(const uint8_t* row) {
    int t = 0;
    for (int c = 0; c < K7_CHANNELS; c++) t += row[2 + c];
    return t;
}

// Scheduled output right now, before master brightness and effects.
void scheduledNow(time_t now, uint8_t ch[K7_CHANNELS]) {
    struct tm t;
    localtime_r(&now, &t);
    interpolateChannels(gLastSchedule, t.tm_hour, t.tm_min, ch);
}

bool lunarOnNow() {
    return (gLunarActive.load() || (gLunarConfig.enabled && !gLunarStopped.load()))
           && lunarWindowActiveNow() && lunarScheduleAllowsNow();
}

// Clouds may run: enabled, automatic mode, no feed/maintenance, clock known,
// not in the lunar window, and the schedule is in its bright part of the day.
bool cloudsAllowedNow(time_t now) {
    if (!gCloudsConfig.enabled || !gLampAutoMode) return false;
    if (gFeedActive || gMaintenanceActive) return false;
    if (!clockSane(now) || lunarOnNow()) return false;

    int peak = 0;
    for (int h = 0; h < K7_SLOTS; h++) peak = max(peak, rowTotal(gLastSchedule[h]));
    if (peak <= 0) return false;

    uint8_t ch[K7_CHANNELS];
    scheduledNow(now, ch);
    int total = 0;
    for (int c = 0; c < K7_CHANNELS; c++) total += ch[c];
    return total * 100 >= peak * DAYLIGHT_PERCENT;
}

// What the lamp should show right now, with the current cloud factor applied.
void outputNow(time_t now, uint8_t ch[K7_CHANNELS]) {
    scheduledNow(now, ch);
    applySiestaDimming(ch);
    applyMasterBrightness(ch);
    applyCloudDimming(ch);
}

void cloudTask(void*) {
    for (;;) {
        time_t now = time(nullptr);
        if (!cloudsAllowedNow(now)) {
            sNextCloudAt = 0;
            vTaskDelay(pdMS_TO_TICKS(IDLE_TICK_MS));
            continue;
        }
        if (sNextCloudAt == 0) sNextCloudAt = now + nextGapSeconds();
        if (now < sNextCloudAt) {
            vTaskDelay(pdMS_TO_TICKS(IDLE_TICK_MS));
            continue;
        }

        // A cloud passes: smooth sin² dip, depth 60-100 % of the configured depth.
        const int   durationSec = MIN_CLOUD_SEC + (int)(random01() * (MAX_CLOUD_SEC - MIN_CLOUD_SEC));
        const float depth = max(10, min(70, gCloudsConfig.depth)) / 100.0f * (0.6f + 0.4f * random01());
        const uint32_t startMs = millis();
        sCloudActive = true;
        Serial.printf("[clouds] cloud for %ds, depth %d%%\n", durationSec, (int)roundf(depth * 100));

        uint8_t lastSent[K7_CHANNELS] = {};
        bool haveLast = false;
        while (true) {
            float x = (millis() - startMs) / (durationSec * 1000.0f);
            now = time(nullptr);
            if (x >= 1.0f || !cloudsAllowedNow(now)) break;
            float s = sinf((float)M_PI * x);
            sFactorPermille = (int)roundf((1.0f - depth * s * s) * 1000.0f);

            uint8_t ch[K7_CHANNELS];
            outputNow(now, ch);
            if (!haveLast || memcmp(ch, lastSent, K7_CHANNELS) != 0) {
                if (sendHandLuminance("clouds", ch)) {
                    memcpy(lastSent, ch, K7_CHANNELS);
                    haveLast = true;
                }
            }
            vTaskDelay(pdMS_TO_TICKS(TICK_MS));
        }

        // Back to the scheduled output, unless feed/maintenance/manual took over.
        sFactorPermille = 1000;
        sCloudActive = false;
        now = time(nullptr);
        if (gLampAutoMode && !gFeedActive && !gMaintenanceActive && clockSane(now) && !lunarOnNow()) {
            uint8_t ch[K7_CHANNELS];
            outputNow(now, ch);
            sendHandLuminance("clouds", ch);
        }
        sNextCloudAt = now + nextGapSeconds();
    }
}

}  // namespace

bool cloudPassing() { return sCloudActive.load(); }

void applyCloudDimming(uint8_t ch[K7_CHANNELS]) {
    int f = sFactorPermille.load();
    if (f >= 1000) return;
    for (int i = 0; i < K7_CHANNELS; i++)
        ch[i] = (uint8_t)max(0, min(100, (int)roundf(ch[i] * f / 1000.0f)));
}

void applyCloudsDoc(JsonVariantConst src) {
    if (src["enabled"].is<bool>())  gCloudsConfig.enabled   = src["enabled"].as<bool>();
    if (src["depth"].is<int>())     gCloudsConfig.depth     = max(10, min(70, src["depth"].as<int>()));
    if (src["frequency"].is<int>()) gCloudsConfig.frequency = max(1, min(3, src["frequency"].as<int>()));
    if (!gCloudsConfig.enabled) sNextCloudAt = 0;
}

void buildCloudsDoc(JsonDocument& doc) {
    doc["enabled"]   = gCloudsConfig.enabled;
    doc["depth"]     = gCloudsConfig.depth;
    doc["frequency"] = gCloudsConfig.frequency;
    doc["active"]    = sCloudActive.load();
    doc["factor"]    = sFactorPermille.load() / 10;   // current output, % of scheduled
    time_t now = time(nullptr);
    doc["daylight"]  = gCloudsConfig.enabled && cloudsAllowedNow(now);
    long next = sNextCloudAt.load();
    doc["next_in"]   = (next > 0 && next > now) ? (long)(next - now) : 0;
}

void loadCloudsConfig() {
    if (!UserDataFS.exists(CLOUDS_FILE)) return;
    File f = UserDataFS.open(CLOUDS_FILE, "r");
    if (!f) return;
    JsonDocument doc;
    if (deserializeJson(doc, f) == DeserializationError::Ok)
        applyCloudsDoc(doc.as<JsonVariantConst>());
    f.close();
}

void saveCloudsConfig() {
    File f = UserDataFS.open(CLOUDS_FILE, "w");
    if (!f) return;
    JsonDocument doc;
    doc["enabled"]   = gCloudsConfig.enabled;
    doc["depth"]     = gCloudsConfig.depth;
    doc["frequency"] = gCloudsConfig.frequency;
    serializeJson(doc, f);
    f.close();
}

void startCloudTask() {
    xTaskCreatePinnedToCore(cloudTask, "clouds", 4096, nullptr, 2, nullptr, 0);
}
