#include <M5EPD.h>
#include <WiFi.h>
#include <esp_sntp.h>
#include <atomic>
#include <time.h>
#include <sys/time.h>
#include "config.h"
#include "airplay_client.h"
#include "ble_scanner.h"
#include "debug_console.h"
#include "display.h"
#include "weather_client.h"

static DisplaySensorData co2Sensor = {};
static DisplaySensorData outdoorSensor = {};
static Co2History co2History;
static DailyRange outdoorRange;
static WeatherCache weatherCache = {};
static NowPlayingView nowPlayingView;
static bool ntpSyncPending = true;
static uint32_t lastNtpSyncMs = 0;
static uint32_t lastUpdateMs = 0;
static bool displayReady = false;  // 最初のセンサー受信が終わるまで描画しない

// SNTPのコールバックはネットワーク側のタスクから呼ばれる。
static std::atomic<bool> ntpResponseReceived{false};

static void onNtpTimeSynced(struct timeval*) {
    ntpResponseReceived.store(true);
}

static bool connectWiFi() {
    Serial.println("[WiFi] Connecting...");
    WiFi.begin(WIFI_SSID, WIFI_PASS);

    int retries = 0;
    while (WiFi.status() != WL_CONNECTED && retries < 40) {
        delay(500);
        Serial.print(".");
        retries++;
    }
    Serial.println();

    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("[WiFi] Connection failed");
        return false;
    }
    Serial.println("[WiFi] Connected");
    return true;
}

static bool syncNTP() {
    // getLocalTime()だけでは、前回の同期やRTCから復元した時刻も成功扱いになる。
    // 今回のリクエストに対するSNTPの同期完了通知を待つ。
    esp_sntp_stop();
    ntpResponseReceived.store(false);
    sntp_set_sync_mode(SNTP_SYNC_MODE_IMMED);
    sntp_set_time_sync_notification_cb(onNtpTimeSynced);
    Serial.printf("[NTP] Waiting for fresh response from %s (system epoch=%ld)\n",
                  NTP_SERVER, (long)time(nullptr));
    const uint32_t syncStartedAt = millis();
    configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, NTP_SERVER);

    while (!ntpResponseReceived.load()
           && (uint32_t)(millis() - syncStartedAt) < NTP_SYNC_TIMEOUT_MS) {
        delay(10);
    }
    esp_sntp_stop();
    sntp_set_time_sync_notification_cb(nullptr);

    bool ok = false;
    if (ntpResponseReceived.load()) {
        const time_t syncedTime = time(nullptr);
        struct tm timeinfo;
        localtime_r(&syncedTime, &timeinfo);
        Serial.printf("[NTP] Fresh response received after %lu ms\n",
                      (unsigned long)(millis() - syncStartedAt));
        Serial.printf("[NTP] Time: %04d/%02d/%02d %02d:%02d:%02d\n",
                      timeinfo.tm_year + 1900, timeinfo.tm_mon + 1,
                      timeinfo.tm_mday, timeinfo.tm_hour,
                      timeinfo.tm_min, timeinfo.tm_sec);

        rtc_time_t rtcTime;
        rtcTime.hour = timeinfo.tm_hour;
        rtcTime.min  = timeinfo.tm_min;
        rtcTime.sec  = timeinfo.tm_sec;

        rtc_date_t rtcDate;
        rtcDate.year = timeinfo.tm_year + 1900;
        rtcDate.mon  = timeinfo.tm_mon + 1;
        rtcDate.day  = timeinfo.tm_mday;
        rtcDate.week = timeinfo.tm_wday;
        ok = M5.RTC.setTime(&rtcTime) && M5.RTC.setDate(&rtcDate);
        Serial.println(ok ? "[NTP] RTC updated" : "[NTP] RTC update failed");
    } else {
        Serial.println("[NTP] No fresh response; keeping RTC unchanged");
    }

    return ok;
}

static time_t rtcToEpoch(const rtc_date_t& date, const rtc_time_t& time) {
    if (date.year < 2024 || date.mon < 1 || date.mon > 12 || date.day < 1 ||
        date.day > 31 || time.hour > 23 || time.min > 59 || time.sec > 59) return 0;
    struct tm t = {};
    t.tm_year = date.year - 1900;
    t.tm_mon  = date.mon - 1;
    t.tm_mday = date.day;
    t.tm_hour = time.hour;
    t.tm_min  = time.min;
    t.tm_sec  = time.sec;
    t.tm_isdst = -1;
    return mktime(&t);
}

static void updateNetworkData() {
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("[WiFi] Not connected; will retry on next update");
        WiFi.begin(WIFI_SSID, WIFI_PASS);
        return;
    }
    if (ntpSyncPending || (uint32_t)(millis() - lastNtpSyncMs) >= NTP_SYNC_INTERVAL_SEC * 1000UL) {
        ntpSyncPending = !syncNTP();
        if (ntpSyncPending) Serial.println("[NTP] Will retry on next update");
        else lastNtpSyncMs = millis();
    }
    if (weatherConfigured() && weatherNeedsRefresh(weatherCache, time(nullptr))) {
        if (!weatherFetch(weatherCache)) Serial.println("[Weather] Will retry on next update");
    }
}

// Returns whether the scan received new data.
static bool storeSensor(const char* name, const SensorData& scan, DisplaySensorData& stored) {
    const time_t now = time(nullptr);
    if (scan.hasData) {
        stored.temperature     = scan.temperature;
        stored.humidity        = scan.humidity;
        stored.co2             = scan.co2;
        stored.hasData         = true;
        stored.updateTimestamp = now - (time_t)((uint32_t)(millis() - scan.receivedAtMs) / 1000);
    }
    Serial.printf("[Data] %s: temp=%.1f, hum=%.1f, co2=%d (%s, age=%lds)\n",
                  name, stored.temperature, stored.humidity, stored.co2,
                  scan.hasData ? "updated" : "no new data, using cached",
                  stored.updateTimestamp ? (long)(now - stored.updateTimestamp) : -1L);
    return scan.hasData;
}

static void draw() {
    const time_t now = time(nullptr);
    const uint32_t startedAt = millis();
    ScreenData screen = {co2Sensor, co2History, outdoorSensor, outdoorRange,
                         weatherForDisplay(weatherCache, now), nowPlayingView.visible()};
    debugScreen(screen, now);
    displayDraw(screen, now);
    Serial.printf("[Display] Drawn in %lu ms (heap=%u, min=%u, psram=%u, uptime=%lus)\n",
                  (unsigned long)(millis() - startedAt),
                  heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                  heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                  ESP.getFreePsram(), millis() / 1000);
}

void setup() {
    // Wi-Fi, Bluetooth and TLS compete for internal RAM; move other allocations to PSRAM.
    heap_caps_malloc_extmem_enable(512);
    M5.begin(false, false, true, false, true);

    setenv("TZ", "JST-9", 1);
    tzset();

    Serial.printf("\n==== M5Paper Home Sensors Viewer (reset reason %d) ====\n",
                  (int)esp_reset_reason());

    displayInit();

    // Restore the hardware RTC so the clock is usable even if NTP is unreachable.
    rtc_time_t rtcTime = {};
    rtc_date_t rtcDate = {};
    M5.RTC.getTime(&rtcTime);
    M5.RTC.getDate(&rtcDate);
    const time_t rtcEpoch = rtcToEpoch(rtcDate, rtcTime);
    if (weatherTimeValid(rtcEpoch)) {
        struct timeval tv = {rtcEpoch, 0};
        settimeofday(&tv, nullptr);
    }
    weatherCheckLocation(weatherCache);

    connectWiFi();
    updateNetworkData();
    airplayStart();
    lastUpdateMs = millis();
    if (!bleStartScan(BLE_SCAN_DURATION_SEC)) displayReady = true;
}

void loop() {
    bool redraw = false;

    if (bleScanFinished()) {
        if (storeSensor("CO2", getCO2SensorData(), co2Sensor)) {
            co2History.add(co2Sensor.updateTimestamp, co2Sensor.co2);
        }
        if (storeSensor("Outdoor", getOutdoorMeterData(), outdoorSensor)) {
            outdoorRange.add(outdoorSensor.updateTimestamp, outdoorSensor.temperature);
        }
        displayReady = true;
        redraw = true;
    }

    if ((uint32_t)(millis() - lastUpdateMs) >= UPDATE_INTERVAL_SEC * 1000UL) {
        lastUpdateMs = millis();
        updateNetworkData();
        // 受信できなくても、日付と天気の表示は更新する。
        if (!bleStartScan(BLE_SCAN_DURATION_SEC)) redraw = true;
    }

    NowPlaying nowPlaying;
    bool connected = airplayGetNowPlaying(nowPlaying);
    if (debugConsole(connected, nowPlaying)) redraw = true;
    if (nowPlayingView.update(connected, nowPlaying, millis())) redraw = true;

    if (redraw && displayReady) draw();
    delay(50);
}
