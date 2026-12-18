// K7 Controller Plus — over-the-air updates from the browser.
//
// The lamp network has no internet, so the controller cannot fetch updates.
// The person downloads a .k7plus package from the flash page, joins the lamp
// WiFi and uploads it at /update. The page splits the package and sends:
//
//   POST /api/update/app?size=&md5=&target=   firmware → the inactive OTA slot
//   POST /api/update/fs?size=&md5=            web UI image → the "spiffs" partition
//   POST /api/update/reboot
//
// The firmware goes to the slot that is not running and only becomes the boot
// slot once it is fully written and its MD5 matches, so an interrupted upload
// leaves the current firmware in place. The /update page is embedded in the
// firmware, so it still works if the web UI files are missing or damaged.

#include "PlusOta.h"
#include "BuildInfo.h"
#include "PlusUpdatePage.h"
#include "PlusControl.h"
#include <LittleFS.h>
#include <MD5Builder.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>

namespace {

constexpr uint32_t SECTOR = 4096;

struct UploadState {
    bool     active = false;
    bool     failed = false;
    String   error;
    size_t   expected = 0;
    size_t   written  = 0;
    String   md5;
    // filesystem only
    const esp_partition_t* part = nullptr;
    size_t   erasedTo = 0;
    MD5Builder hasher;
};

UploadState sApp;
UploadState sFs;

void sendJson(WebServer& srv, int code, const String& body) {
    srv.send(code, "application/json", body);
}

String jsonEscape(const String& s) {
    String out;
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        if ((uint8_t)c >= 0x20) out += c;
    }
    return out;
}

void fail(UploadState& st, const String& msg) {
    if (!st.failed) {
        st.failed = true;
        st.error  = msg;
        Serial.printf("[ota] %s\n", msg.c_str());
    }
}

void reset(UploadState& st) {
    st.active = false; st.failed = false; st.error = "";
    st.expected = 0; st.written = 0; st.md5 = "";
    st.part = nullptr; st.erasedTo = 0;
}

bool validMd5(const String& s) {
    if (s.length() != 32) return false;
    for (char c : s) if (!isxdigit((unsigned char)c)) return false;
    return true;
}

const esp_partition_t* uiPartition() {
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "spiffs");
}

void restartTask(void*) {
    vTaskDelay(pdMS_TO_TICKS(800));
    ESP.restart();
}

// ── Firmware upload ──────────────────────────────────────────────────────────
void handleAppUpload(WebServer& srv) {
    HTTPUpload& up = srv.upload();
    switch (up.status) {
    case UPLOAD_FILE_START: {
        reset(sApp);
        sApp.active   = true;
        sApp.expected = srv.arg("size").toInt();
        sApp.md5      = srv.arg("md5");
        String target = srv.arg("target");
        const char* mine = K7_STRINGIFY(K7_BUILD_TARGET);
        if (target != mine) { fail(sApp, String("This package is for ") + target + ", this board is " + mine); break; }
        if (!validMd5(sApp.md5) || sApp.expected == 0) { fail(sApp, "Missing size or checksum"); break; }
        const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
        if (!next) { fail(sApp, "This controller has no second firmware slot. Flash it once over USB from the flash page."); break; }
        if (sApp.expected > next->size) { fail(sApp, "Firmware is larger than the update slot"); break; }
        if (!Update.begin(sApp.expected, U_FLASH)) { fail(sApp, String("Cannot start update: ") + Update.errorString()); break; }
        Update.setMD5(sApp.md5.c_str());
        Serial.printf("[ota] firmware upload started (%u bytes) → %s\n", (unsigned)sApp.expected, next->label);
        break;
    }
    case UPLOAD_FILE_WRITE:
        if (sApp.failed || !sApp.active) break;
        if (Update.write(up.buf, up.currentSize) != up.currentSize) {
            fail(sApp, String("Write failed: ") + Update.errorString());
            Update.abort();
            break;
        }
        sApp.written += up.currentSize;
        break;
    case UPLOAD_FILE_END:
        if (sApp.failed || !sApp.active) break;
        if (sApp.written != sApp.expected) { fail(sApp, "Upload incomplete"); Update.abort(); break; }
        if (!Update.end(true)) { fail(sApp, String("Firmware check failed: ") + Update.errorString()); break; }
        Serial.println("[ota] firmware written and verified; it will start after reboot");
        break;
    case UPLOAD_FILE_ABORTED:
        fail(sApp, "Upload interrupted");
        Update.abort();
        break;
    }
}

// ── Web UI image upload ──────────────────────────────────────────────────────
// Update.h cannot target a partition by label and the first SPIFFS-type
// partition is the user data one, so this writes the "spiffs" partition
// directly. The image may be trimmed of trailing 0xFF: LittleFS ignores
// blocks its metadata does not reference.
void handleFsUpload(WebServer& srv) {
    HTTPUpload& up = srv.upload();
    switch (up.status) {
    case UPLOAD_FILE_START: {
        reset(sFs);
        sFs.active   = true;
        sFs.expected = srv.arg("size").toInt();
        sFs.md5      = srv.arg("md5");
        sFs.part     = uiPartition();
        if (!sFs.part) { fail(sFs, "Web UI partition not found"); break; }
        if (!validMd5(sFs.md5) || sFs.expected == 0) { fail(sFs, "Missing size or checksum"); break; }
        if (sFs.expected > sFs.part->size) { fail(sFs, "Web UI image is larger than its partition"); break; }
        LittleFS.end();
        sFs.hasher.begin();
        Serial.printf("[ota] web UI upload started (%u bytes)\n", (unsigned)sFs.expected);
        break;
    }
    case UPLOAD_FILE_WRITE: {
        if (sFs.failed || !sFs.active) break;
        size_t end = sFs.written + up.currentSize;
        if (end > sFs.expected) { fail(sFs, "More data than announced"); break; }
        while (sFs.erasedTo < end) {
            if (esp_partition_erase_range(sFs.part, sFs.erasedTo, SECTOR) != ESP_OK) { fail(sFs, "Erase failed"); break; }
            sFs.erasedTo += SECTOR;
        }
        if (sFs.failed) break;
        if (esp_partition_write(sFs.part, sFs.written, up.buf, up.currentSize) != ESP_OK) { fail(sFs, "Write failed"); break; }
        sFs.hasher.add(up.buf, up.currentSize);
        sFs.written = end;
        break;
    }
    case UPLOAD_FILE_END:
        if (sFs.failed || !sFs.active) break;
        if (sFs.written != sFs.expected) { fail(sFs, "Upload incomplete"); break; }
        sFs.hasher.calculate();
        if (!sFs.hasher.toString().equalsIgnoreCase(sFs.md5)) { fail(sFs, "Web UI checksum mismatch, send it again"); break; }
        Serial.println("[ota] web UI written and verified");
        break;
    case UPLOAD_FILE_ABORTED:
        fail(sFs, "Upload interrupted");
        break;
    }
}

void finish(WebServer& srv, UploadState& st, bool remountUi) {
    if (remountUi) LittleFS.begin(false);
    bool ok = st.active && !st.failed;
    String body = ok ? String("{\"ok\":true,\"written\":") + st.written + "}"
                     : String("{\"ok\":false,\"error\":\"") + jsonEscape(st.error.length() ? st.error : "No file received") + "\"}";
    reset(st);
    sendJson(srv, ok ? 200 : 400, body);
}

}  // namespace

void setupPlusOta(WebServer& server) {
    server.on("/update", HTTP_GET, [&server]() {
        server.sendHeader("Cache-Control", "no-store");
        server.send_P(200, "text/html", PLUS_UPDATE_PAGE);
    });

    server.on("/api/update/info", HTTP_GET, [&server]() {
        const esp_partition_t* running = esp_ota_get_running_partition();
        const esp_partition_t* next    = esp_ota_get_next_update_partition(nullptr);
        const esp_partition_t* ui      = uiPartition();
        String body = String("{\"firmware\":\"") + K7_STRINGIFY(K7_FIRMWARE_VERSION) +
                      "\",\"target\":\"" + K7_STRINGIFY(K7_BUILD_TARGET) +
                      "\",\"running\":\"" + (running ? running->label : "?") +
                      "\",\"ota_ready\":" + (next ? "true" : "false") +
                      ",\"app_slot_size\":" + (next ? next->size : 0) +
                      ",\"ui_size\":" + (ui ? ui->size : 0) +
                      ",\"name\":\"" + jsonEscape(gPlusConfig.name) + "\"}";
        sendJson(server, 200, body);
    });

    server.on("/api/update/app", HTTP_POST,
              [&server]() { finish(server, sApp, false); },
              [&server]() { handleAppUpload(server); });

    server.on("/api/update/fs", HTTP_POST,
              [&server]() { finish(server, sFs, true); },
              [&server]() { handleFsUpload(server); });

    server.on("/api/update/reboot", HTTP_POST, [&server]() {
        sendJson(server, 200, "{\"ok\":true}");
        xTaskCreate(restartTask, "ota-restart", 2048, nullptr, 1, nullptr);
    });
}
