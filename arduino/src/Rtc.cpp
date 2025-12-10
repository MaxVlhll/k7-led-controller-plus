#include "Rtc.h"
#include <Arduino.h>
#include <Wire.h>
#include <sys/time.h>

#ifndef K7_RTC_SDA
#define K7_RTC_SDA SDA
#endif
#ifndef K7_RTC_SCL
#define K7_RTC_SCL SCL
#endif

namespace {

constexpr uint8_t  DS3231_ADDR   = 0x68;
constexpr uint8_t  REG_SECONDS   = 0x00;
constexpr uint8_t  REG_CONTROL   = 0x0E;
constexpr uint8_t  REG_STATUS    = 0x0F;
constexpr uint8_t  CTRL_EOSC     = 0x80;  // 1 = oscillator stops on battery
constexpr uint8_t  STATUS_OSF    = 0x80;  // oscillator stopped at some point
constexpr time_t   MIN_SANE_TIME = 1700000000;  // same threshold as Effects.cpp

bool sPresent = false;

uint8_t bcd2bin(uint8_t v) { return (v & 0x0F) + 10 * (v >> 4); }
uint8_t bin2bcd(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

bool readRegs(uint8_t reg, uint8_t* buf, size_t len) {
    Wire.beginTransmission(DS3231_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(DS3231_ADDR, (uint8_t)len) != len) return false;
    for (size_t i = 0; i < len; i++) buf[i] = Wire.read();
    return true;
}

bool writeRegs(uint8_t reg, const uint8_t* buf, size_t len) {
    Wire.beginTransmission(DS3231_ADDR);
    Wire.write(reg);
    Wire.write(buf, len);
    return Wire.endTransmission() == 0;
}

// Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant).
int64_t daysFromCivil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t  era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

bool oscillatorStopped(bool& stopped) {
    uint8_t status;
    if (!readRegs(REG_STATUS, &status, 1)) return false;
    stopped = (status & STATUS_OSF) != 0;
    return true;
}

}  // namespace

bool rtcBegin() {
    Wire.begin(K7_RTC_SDA, K7_RTC_SCL);
    Wire.setClock(100000);
    Wire.beginTransmission(DS3231_ADDR);
    sPresent = (Wire.endTransmission() == 0);
    if (!sPresent) {
        Serial.println("[rtc] no DS3231 found — clock comes from the browser only");
        return false;
    }

    // Make sure the oscillator keeps running on the backup battery.
    uint8_t ctrl;
    if (readRegs(REG_CONTROL, &ctrl, 1) && (ctrl & CTRL_EOSC)) {
        ctrl &= ~CTRL_EOSC;
        writeRegs(REG_CONTROL, &ctrl, 1);
    }
    Serial.printf("[rtc] DS3231 found (SDA=%d SCL=%d)\n", (int)K7_RTC_SDA, (int)K7_RTC_SCL);
    return true;
}

bool rtcPresent() { return sPresent; }

bool rtcRead(time_t& out) {
    if (!sPresent) return false;

    bool stopped = true;
    if (!oscillatorStopped(stopped) || stopped) return false;

    uint8_t r[7];
    if (!readRegs(REG_SECONDS, r, sizeof(r))) return false;

    const int sec  = bcd2bin(r[0] & 0x7F);
    const int min  = bcd2bin(r[1] & 0x7F);
    int       hour;
    if (r[2] & 0x40) {                       // 12-hour mode (not used by us)
        hour = bcd2bin(r[2] & 0x1F) % 12;
        if (r[2] & 0x20) hour += 12;
    } else {
        hour = bcd2bin(r[2] & 0x3F);
    }
    const int day   = bcd2bin(r[4] & 0x3F);
    const int month = bcd2bin(r[5] & 0x1F);
    const int year  = 2000 + bcd2bin(r[6]) + ((r[5] & 0x80) ? 100 : 0);

    if (sec > 59 || min > 59 || hour > 23 || day < 1 || day > 31 || month < 1 || month > 12)
        return false;

    const time_t t = (time_t)(daysFromCivil(year, month, day) * 86400LL
                              + hour * 3600 + min * 60 + sec);
    if (t < MIN_SANE_TIME) return false;
    out = t;
    return true;
}

bool rtcTimeValid() {
    time_t t;
    return rtcRead(t);
}

bool rtcWrite(time_t t) {
    if (!sPresent || t < MIN_SANE_TIME) return false;

    struct tm tm;
    gmtime_r(&t, &tm);   // system clock holds local wall time with no TZ applied
    const int yearOffset = tm.tm_year + 1900 - 2000;   // 0..199
    if (yearOffset < 0 || yearOffset > 199) return false;

    uint8_t r[7];
    r[0] = bin2bcd(tm.tm_sec);
    r[1] = bin2bcd(tm.tm_min);
    r[2] = bin2bcd(tm.tm_hour);                       // 24-hour mode
    r[3] = bin2bcd(tm.tm_wday + 1);                   // 1..7
    r[4] = bin2bcd(tm.tm_mday);
    r[5] = bin2bcd(tm.tm_mon + 1) | (yearOffset >= 100 ? 0x80 : 0);
    r[6] = bin2bcd(yearOffset % 100);
    if (!writeRegs(REG_SECONDS, r, sizeof(r))) return false;

    // Time is now trustworthy: clear the oscillator-stop flag.
    uint8_t status;
    if (!readRegs(REG_STATUS, &status, 1)) return false;
    status &= ~STATUS_OSF;
    return writeRegs(REG_STATUS, &status, 1);
}

bool rtcRestoreSystemClock() {
    time_t t;
    if (!rtcRead(t)) return false;
    struct timeval tv = {t, 0};
    settimeofday(&tv, nullptr);
    return true;
}
