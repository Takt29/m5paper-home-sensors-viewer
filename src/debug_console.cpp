#ifdef DEBUG_CONSOLE

#include "debug_console.h"
#include "airplay_client.h"
#include <WiFi.h>
#include <math.h>

struct Sample {
    const char* title;
    const char* artist;
    const char* album;
};

static const Sample SAMPLES[] = {
    {"", "", ""},
    {"とても長い曲名を二行に収めて最後を省略できるか確かめるための曲名です",
     "長いアーティスト名 feat. もう一人の長いアーティスト名",
     "長いアルバム名 (Deluxe Edition) [Original Soundtrack]"},
    {"Supercalifragilistic Expialidocious – Live 🎆", "Beyoncé & The “Quotes”", "gjpqy ÄÖÜ"},
    {"晴れの海、直角と骨。「令和の亀」", "剝・塡・頰・髙﨑 / 你・她", "Łódź – Ōsaka™ ♯♭ ß"},
    {"夜", "", ""},
};

static const int SCREEN_SAMPLES = 4;
static int screenSample = -1;  // -1 shows the measured values

static void fillHistory(Co2History& history, time_t now, int from, int to) {
    history = Co2History();
    for (int i = 0; i <= 72; ++i) {
        if (i > 20 && i < 30) continue;  // A gap in reception
        history.add(now - (72 - i) * 300, from + (to - from) * i / 72 + (int)(60 * sinf(i * 0.3f)));
    }
}

void debugScreen(ScreenData& screen, time_t now) {
    if (screenSample < 0) return;
    screen.outdoorRange = DailyRange();
    screen.outdoorRange.add(now, -10.8f);
    screen.outdoorRange.add(now, -0.3f);
    WeatherIcon icon = WeatherIcon::Snow;
    int co2 = 1620;
    if (screenSample == 0) {  // The widest values, needing ventilation
        fillHistory(screen.co2History, now, 500, co2);
    } else if (screenSample == 1) {  // Between the thresholds, falling
        co2 = 1180;
        icon = WeatherIcon::PartlyCloudy;
        fillHistory(screen.co2History, now, 3000, co2);
    } else if (screenSample == 2) {  // Both sensors silent, forecast late
        icon = WeatherIcon::Rain;
        fillHistory(screen.co2History, now - 3600, 900, 600);
    } else {  // Nothing received yet
        screen.co2 = screen.outdoor = DisplaySensorData();
        screen.co2History = Co2History();
        screen.outdoorRange = DailyRange();
        screen.weather = weatherForDisplay(WeatherCache(), now);
        return;
    }
    const bool silent = screenSample == 2;
    screen.co2 = {28.8f, 100, (uint16_t)co2, true, silent ? now - 3600 : now};
    screen.outdoor = {-10.5f, 100, 0, true, silent ? now - 86400 : now};
    DisplayWeatherData& weather = screen.weather;
    weather.icon = icon;
    weather.maxTemp = -10;
    weather.minTemp = -12;
    weather.hasMaxTemp = weather.hasMinTemp = weather.tomorrow = true;
    weather.probability = weather.windowProbability[0] = weather.windowProbability[1] = 100;
    weather.updatedAt = silent ? now - 3 * 3600 : now;
}

bool debugConsole(bool& connected, NowPlaying& nowPlaying) {
    static int sample = -1;  // -1 shows the real state
    const int command = Serial.available() ? Serial.read() : -1;
    if (command == 's') displayDumpFrame();
    if (command == 'd') airplayDebugDisconnect();
    if (command == 'w') WiFi.disconnect();
    if (command == 't') {
        const int count = sizeof(SAMPLES) / sizeof(SAMPLES[0]);
        sample = sample + 1 < count ? sample + 1 : -1;
        Serial.printf("[Debug] Sample %d\n", sample);
    }
    if (command == 'v') {
        screenSample = screenSample + 1 < SCREEN_SAMPLES ? screenSample + 1 : -1;
        Serial.printf("[Debug] Values %d\n", screenSample);
    }
    if (sample < 0) return command == 'v';
    connected = true;
    nowPlaying.title = SAMPLES[sample].title;
    nowPlaying.artist = SAMPLES[sample].artist;
    nowPlaying.album = SAMPLES[sample].album;
    nowPlaying.playing = !nowPlaying.title.empty();
    return command == 'v';
}

#endif
