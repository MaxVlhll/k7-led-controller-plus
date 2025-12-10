#pragma once
#include <ctime>

// Optional DS3231 real-time clock on I2C (address 0x68).
//
// The lamp network has no internet, so the controller clock is normally set by
// the browser (POST /api/time). Without an RTC, a power cut leaves the clock
// unset until someone opens the web UI, and scheduled pushes are skipped.
// With a DS3231 fitted, the clock is restored at boot and kept in sync.
//
// The controller stores *local wall-clock time* in the system clock (the browser
// sends Date.now() shifted by its timezone offset), so the RTC stores the same
// local wall-clock time. Daylight-saving changes are picked up the next time a
// browser opens the UI, exactly as without an RTC.
//
// Wiring (3.3 V): XIAO ESP32-S3  SDA = D4 (GPIO5), SCL = D5 (GPIO6)
//                 ESP32-S3 SuperMini / DevKitC  SDA = GPIO8, SCL = GPIO9
// Override with -DK7_RTC_SDA=<gpio> -DK7_RTC_SCL=<gpio> in platformio.ini.
// Everything is a no-op when no DS3231 answers on the bus.

// Probe the bus. Returns true when a DS3231 is present.
bool rtcBegin();

// True when a DS3231 answered at boot.
bool rtcPresent();

// True when the RTC holds a trustworthy time (present, oscillator never
// stopped since the last write, and the stored date is plausible).
bool rtcTimeValid();

// Read the RTC. Returns false if absent, unreadable or not valid.
bool rtcRead(time_t& out);

// Write the RTC and clear its oscillator-stop flag. Returns false on failure.
bool rtcWrite(time_t t);

// If the RTC holds a valid time, set the system clock from it.
// Returns true when the system clock was set.
bool rtcRestoreSystemClock();
