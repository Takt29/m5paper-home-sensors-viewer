#pragma once

#include <M5EPD.h>
#include <time.h>
#include "now_playing.h"
#include "sensor_history.h"
#include "weather.h"

struct DisplaySensorData {
    float temperature;
    float humidity;
    uint16_t co2;
    bool hasData;
    time_t updateTimestamp;
};

struct ScreenData {
    DisplaySensorData co2;
    Co2History co2History;
    DisplaySensorData outdoor;
    DailyRange outdoorRange;
    DisplayWeatherData weather;
    NowPlaying nowPlaying;
};

void displayInit();
// While a song is playing, it takes the place of the large forecast.
void displayDraw(const ScreenData& data, time_t now);

#ifdef DEBUG_CONSOLE
void displayDumpFrame();
#endif
