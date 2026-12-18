#include "PlusApi.h"
#include "Clouds.h"
#include "PlusOta.h"
#include "PlusControl.h"
#include "Config.h"
#include "Storage.h"
#include <ArduinoJson.h>

namespace {

void sendDoc(WebServer& srv, const JsonDocument& doc, int code = 200) {
    String out;
    serializeJson(doc, out);
    srv.send(code, "application/json", out);
}

void sendErr(WebServer& srv, const char* msg, int code) {
    JsonDocument doc;
    doc["error"] = msg;
    sendDoc(srv, doc, code);
}

// Light-dose calibration: one PAR reading and the summed channel output (%)
// the lamp was sending at that moment. The UI scales the day's output by it.
void loadDli(JsonDocument& doc) {
    doc.clear();
    if (!UserDataFS.exists(DLI_FILE)) return;
    File f = UserDataFS.open(DLI_FILE, "r");
    if (!f) return;
    if (deserializeJson(doc, f) != DeserializationError::Ok) doc.clear();
    f.close();
}

}  // namespace

void setupPlusApi(WebServer& server) {
    setupPlusOta(server);   // /update page + /api/update/*

    // ── /api/clouds/* ────────────────────────────────────────────────────────
    server.on("/api/clouds/status", HTTP_GET, [&server]() {
        JsonDocument doc;
        buildCloudsDoc(doc);
        sendDoc(server, doc);
    });
    server.on("/api/clouds/config", HTTP_POST, [&server]() {
        JsonDocument body;
        if (deserializeJson(body, server.arg("plain")) != DeserializationError::Ok) {
            sendErr(server, "Bad JSON", 400);
            return;
        }
        applyCloudsDoc(body.as<JsonVariantConst>());
        saveCloudsConfig();
        JsonDocument doc;
        buildCloudsDoc(doc);
        sendDoc(server, doc);
    });

    // ── /api/plus/config (controller name, lamp refresh) ────────────────────
    server.on("/api/plus/config", HTTP_GET, [&server]() {
        JsonDocument doc;
        buildPlusConfigDoc(doc);
        sendDoc(server, doc);
    });
    server.on("/api/plus/config", HTTP_POST, [&server]() {
        JsonDocument body;
        if (deserializeJson(body, server.arg("plain")) != DeserializationError::Ok) {
            sendErr(server, "Bad JSON", 400);
            return;
        }
        applyPlusConfigDoc(body.as<JsonVariantConst>());
        savePlusConfig();
        JsonDocument doc;
        buildPlusConfigDoc(doc);
        sendDoc(server, doc);
    });

    // ── /api/plus/dli ────────────────────────────────────────────────────────
    server.on("/api/plus/dli", HTTP_GET, [&server]() {
        JsonDocument doc;
        loadDli(doc);
        if (doc.isNull()) doc.to<JsonObject>();
        sendDoc(server, doc);
    });
    server.on("/api/plus/dli", HTTP_POST, [&server]() {
        JsonDocument body;
        if (deserializeJson(body, server.arg("plain")) != DeserializationError::Ok) {
            sendErr(server, "Bad JSON", 400);
            return;
        }
        float par    = body["par"] | 0.0f;
        int   refSum = body["ref_sum"] | 0;
        if (par <= 0) {                        // clear the calibration
            UserDataFS.remove(DLI_FILE);
            JsonDocument empty;
            empty.to<JsonObject>();
            sendDoc(server, empty);
            return;
        }
        if (par > 3000 || refSum <= 0 || refSum > 600) {
            sendErr(server, "PAR must be 1-3000 and the lamp must be lit when measuring", 400);
            return;
        }
        JsonDocument doc;
        doc["par"]         = par;
        doc["ref_sum"]     = refSum;
        doc["measured_at"] = body["measured_at"] | (long long)time(nullptr) * 1000LL;
        File f = UserDataFS.open(DLI_FILE, "w");
        if (!f) { sendErr(server, "Failed to save", 500); return; }
        serializeJson(doc, f);
        f.close();
        sendDoc(server, doc);
    });
}
