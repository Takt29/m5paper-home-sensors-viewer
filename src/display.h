#pragma once

#include <M5EPD.h>
#include <time.h>
#include "now_playing.h"
#include "weather.h"

struct DisplaySensorData {
    float temperature;
    float humidity;
    uint16_t co2;
    bool hasData;
    time_t updateTimestamp;
};

void displayInit();
// Uses the compact layout while nowPlaying.playing is true.
void displayDraw(const DisplaySensorData& co2, const DisplaySensorData& outdoor,
                 const DisplayWeatherData& weather, const NowPlaying& nowPlaying,
                 time_t nowEpoch, int batteryPct);

#ifdef DEBUG_CONSOLE
void displayDumpFrame();
#endif
