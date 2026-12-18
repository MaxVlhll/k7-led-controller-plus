#include "PlusControl.h"
#include "Clouds.h"
#include "Config.h"
#include "Effects.h"
#include "Storage.h"
#include <atomic>

PlusConfig gPlusConfig;
volatile uint32_t gPlusLastPreviewMs = 0;

namespace {

constexpr uint32_t CHECK_MS          = 30000;   // how often the task wakes up
constexpr uint32_t PREVIEW_QUIET_MS  = 60000;   // leave live previews alone

std::atomic<uint32_t> sRefreshCount{0};
std::atomic<uint32_t> sLastRefreshMs{0};

void copyName(const char* src) {
    // Keep printable characters only, trimmed, at most 32 bytes
    String s(src ? src : "");
    s.trim();
    String out;
    for (size_t i = 0; i < s.length() && out.length() < sizeof(gPlusConfig.name) - 1; i++) {
        char c = s[i];
        if ((uint8_t)c >= 0x20 && c != '"' && c != '\\' && c != '<' && c != '>') out += c;
    }
    strlcpy(gPlusConfig.name, out.c_str(), sizeof(gPlusConfig.name));
}

void refreshTask(void*) {
    uint32_t last = millis();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(CHECK_MS));
        if (!gPlusConfig.refresh) continue;
        const uint32_t interval = (uint32_t)max(1, min(60, gPlusConfig.refreshMins)) * 60000UL;
        if (millis() - last < interval) continue;

        OutputStatus st;
        getOutputStatus(st);
        if (st.targetMs == 0) continue;                                  // nothing sent yet
        if (millis() - gPlusLastPreviewMs < PREVIEW_QUIET_MS) continue;  // someone is previewing
        if (cloudPassing()) { last = millis(); continue; }               // clouds already send every 2 s

        // Re-send the latest target (the last value the controller meant to show)
        char source[16];
        strlcpy(source, st.source, sizeof(source));
        if (sendHandLuminance(source, st.target)) {
            sRefreshCount++;
            sLastRefreshMs = millis();
        }
        last = millis();
    }
}

}  // namespace

void applyPlusConfigDoc(JsonVariantConst src) {
    if (src["name"].is<const char*>())     copyName(src["name"].as<const char*>());
    if (src["refresh"].is<bool>())         gPlusConfig.refresh = src["refresh"].as<bool>();
    if (src["refresh_minutes"].is<int>())  gPlusConfig.refreshMins = max(1, min(60, src["refresh_minutes"].as<int>()));
}

void buildPlusConfigDoc(JsonDocument& doc) {
    doc["name"]            = gPlusConfig.name;
    doc["refresh"]         = gPlusConfig.refresh;
    doc["refresh_minutes"] = gPlusConfig.refreshMins;
    doc["refresh_count"]   = sRefreshCount.load();
    uint32_t lastMs = sLastRefreshMs.load();
    doc["last_refresh_s"]  = lastMs ? (long)((millis() - lastMs) / 1000) : -1;
}

void loadPlusConfig() {
    if (!UserDataFS.exists(PLUS_FILE)) return;
    File f = UserDataFS.open(PLUS_FILE, "r");
    if (!f) return;
    JsonDocument doc;
    if (deserializeJson(doc, f) == DeserializationError::Ok)
        applyPlusConfigDoc(doc.as<JsonVariantConst>());
    f.close();
}

void savePlusConfig() {
    File f = UserDataFS.open(PLUS_FILE, "w");
    if (!f) return;
    JsonDocument doc;
    doc["name"]            = gPlusConfig.name;
    doc["refresh"]         = gPlusConfig.refresh;
    doc["refresh_minutes"] = gPlusConfig.refreshMins;
    serializeJson(doc, f);
    f.close();
}

void startLampRefreshTask() {
    xTaskCreatePinnedToCore(refreshTask, "lamp_refresh", 4096, nullptr, 1, nullptr, 0);
}
