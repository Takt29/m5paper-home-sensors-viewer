#include "display.h"
#include "config.h"
#include "font_memory.h"
#include "text_layout.h"
#include <SPIFFS.h>
#include <time.h>

static M5EPD_Canvas canvas(&M5.EPD);
static bool fontLoaded = false;

static const char* WEEKDAY_JP[] = {"日", "月", "火", "水", "木", "金", "土"};

static const int SCREEN_W = 540;
static const int SCREEN_H = 960;
static const int MARGIN = 24;

static const char FONT_FILE[] = "/GenSenRoundedJP-R.ttf";
static const int FONT_DATE   = 32;
static const int FONT_BATT   = 24;
static const int FONT_SECT   = 32;
static const int FONT_TAG    = 20;
static const int FONT_LABEL  = 24;
static const int FONT_VALUE  = 80;
static const int FONT_CO2VAL = 104;
static const int FONT_CO2LBL = 24;
static const int FONT_UNIT   = 36;
static const int FONT_UPDATE = 20;
static const int FONT_FORECAST = 52;
static const int FONT_DAILY_RAIN = 84;
static const int FONT_WINDOW_RAIN = 52;
static const int WEATHER_TOP = 716;

// Compact layout, used while a song is playing
static const int FONT_COMPACT = 48;
static const int FONT_TITLE   = 56;
static const int FONT_ARTIST  = 40;
static const int FONT_ALBUM   = 32;
static const int COMPACT_CO2_TOP     = 86;
static const int COMPACT_OUTDOOR_TOP = 216;
static const int COMPACT_WEATHER_TOP = 336;
static const int NOW_PLAYING_TOP     = 546;

// Repeated partial refreshes leave ghosts, so clear them once in a while.
static const int FULL_REFRESH_EVERY = 12;

static const int COL_BLACK = 15;
static const int COL_WHITE = 0;
static const int COL_GRAY_BG = 1;
static const int COL_GRAY_DIV = 6;

static void setFontSize(int size) {
    canvas.setTextSize(size);
    // M5EPD resets these margins on every size change, including the same size.
    // Keep each text background within its own row so it cannot erase labels.
    canvas.setTextFillMargin(0, 0, 0, 0);
}

static void drawBatteryIcon(int x, int y, int pct) {
    canvas.drawRect(x, y, 28, 16, COL_BLACK);
    canvas.fillRect(x + 28, y + 4, 4, 8, COL_BLACK);
    int fillW = (int)(24.0f * pct / 100.0f);
    if (fillW < 1) fillW = 1;
    canvas.fillRect(x + 2, y + 2, fillW, 12, COL_BLACK);
}

static void drawCO2Face(int cx, int cy, int r, uint16_t co2) {
    canvas.drawCircle(cx, cy, r, COL_BLACK);
    canvas.drawCircle(cx, cy, r - 1, COL_BLACK);

    int eyeY = cy - r / 3;
    int eyeGap = r / 3;
    canvas.fillCircle(cx - eyeGap, eyeY, 3, COL_BLACK);
    canvas.fillCircle(cx + eyeGap, eyeY, 3, COL_BLACK);

    int mouthY = cy + r / 4;
    int mouthW = r / 3;
    if (co2 <= CO2_GOOD) {
        // 笑顔 (口が下向きのU字)
        for (int dx = -mouthW; dx <= mouthW; dx++) {
            int dy = -(dx * dx * 4) / (mouthW * mouthW);
            canvas.drawPixel(cx + dx, mouthY + 6 + dy, COL_BLACK);
            canvas.drawPixel(cx + dx, mouthY + 7 + dy, COL_BLACK);
        }
    } else if (co2 <= CO2_WARNING) {
        // 注意 (まっすぐ)
        canvas.drawLine(cx - mouthW, mouthY + 3, cx + mouthW, mouthY + 3, COL_BLACK);
        canvas.drawLine(cx - mouthW, mouthY + 4, cx + mouthW, mouthY + 4, COL_BLACK);
    } else {
        // 危険 (口が上向きの逆U字)
        for (int dx = -mouthW; dx <= mouthW; dx++) {
            int dy = (dx * dx * 4) / (mouthW * mouthW);
            canvas.drawPixel(cx + dx, mouthY + dy, COL_BLACK);
            canvas.drawPixel(cx + dx, mouthY + dy + 1, COL_BLACK);
        }
    }
}

static void drawTagRight(int rightX, int y, const char* text) {
    setFontSize(FONT_TAG);
    canvas.setTextDatum(TR_DATUM);
    int px = 12, py = 6;
    int tw = canvas.drawString(text, rightX - px, y + py + 4); // 日本語フォントの中心線のずれを調整 (TODO: フォントサイズを考慮する)
    int th = FONT_TAG + 4;
    int totalW = tw + px * 2;
    canvas.drawRoundRect(rightX - totalW, y, totalW, th + py * 2, 8, COL_BLACK);
}

static void drawLabeledValue(int x, int y,
                             const char* label, const char* value,
                             const char* unit) {
    setFontSize(FONT_LABEL);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString(label, x, y);

    setFontSize(FONT_VALUE);
    canvas.setTextDatum(TL_DATUM);
    int vw = canvas.drawString(value, x, y + FONT_LABEL + 8);

    setFontSize(FONT_UNIT);
    canvas.setTextDatum(BL_DATUM);
    canvas.drawString(unit, x + vw + 4, y + FONT_LABEL + 8 + FONT_VALUE);
}

static void drawSun(int cx, int cy, int radius) {
    for (int d = 0; d < 4; ++d) canvas.drawCircle(cx, cy, radius - d, COL_BLACK);
    const int inner = radius + 6;
    const int outer = radius + 14;
    for (int d = -1; d <= 1; ++d) {
        canvas.drawLine(cx + inner, cy + d, cx + outer, cy + d, COL_BLACK);
        canvas.drawLine(cx - inner, cy + d, cx - outer, cy + d, COL_BLACK);
        canvas.drawLine(cx + d, cy + inner, cx + d, cy + outer, COL_BLACK);
        canvas.drawLine(cx + d, cy - inner, cx + d, cy - outer, COL_BLACK);
        for (int sx : {-1, 1}) for (int sy : {-1, 1}) {
            canvas.drawLine(cx + sx * (inner * 7 / 10) + d, cy + sy * (inner * 7 / 10),
                            cx + sx * (outer * 7 / 10) + d, cy + sy * (outer * 7 / 10), COL_BLACK);
        }
    }
}

static void drawCloud(int x, int y) {
    // Paint the silhouette, then its inset, so the lobes share one outline.
    for (int inset : {0, 4}) {
        const int color = inset == 0 ? COL_BLACK : COL_WHITE;
        canvas.fillCircle(x + 25, y + 41, 19 - inset, color);
        canvas.fillCircle(x + 47, y + 30, 25 - inset, color);
        canvas.fillCircle(x + 71, y + 42, 18 - inset, color);
        canvas.fillRect(x + 25, y + 38, 47, 22 - inset, color);
    }
}

static void drawWeatherIcon(int x, int y, WeatherIcon icon) {
    if (icon == WeatherIcon::Unknown) {
        setFontSize(FONT_FORECAST);
        canvas.setTextDatum(CC_DATUM);
        canvas.drawString("--", x + 48, y + 48);
        return;
    }
    if (icon == WeatherIcon::Sun) {
        drawSun(x + 48, y + 48, 24);
        return;
    }
    if (icon == WeatherIcon::PartlyCloudy) drawSun(x + 25, y + 26, 12);
    drawCloud(x, y + (icon == WeatherIcon::PartlyCloudy ? 14 : 4));
    if (icon == WeatherIcon::Rain) {
        for (int dx : {26, 48, 70}) canvas.fillRoundRect(x + dx, y + 71, 5, 20, 2, COL_BLACK);
    } else if (icon == WeatherIcon::Snow) {
        for (int dx : {26, 48, 70}) {
            canvas.fillRect(x + dx - 1, y + 73, 3, 15, COL_BLACK);
            canvas.fillRect(x + dx - 7, y + 79, 15, 3, COL_BLACK);
            canvas.drawLine(x + dx - 5, y + 75, x + dx + 5, y + 85, COL_BLACK);
            canvas.drawLine(x + dx - 5, y + 85, x + dx + 5, y + 75, COL_BLACK);
        }
    } else if (icon == WeatherIcon::Fog) {
        canvas.fillRoundRect(x + 12, y + 73, 72, 4, 2, COL_BLACK);
        canvas.fillRoundRect(x + 20, y + 85, 56, 4, 2, COL_BLACK);
    } else if (icon == WeatherIcon::Thunder) {
        canvas.fillTriangle(x + 49, y + 67, x + 35, y + 82, x + 53, y + 82, COL_BLACK);
        canvas.fillTriangle(x + 43, y + 78, x + 61, y + 78, x + 43, y + 96, COL_BLACK);
    }
}

static void drawWeatherValue(int centerX, int bottomY, int size, const char* value, const char* unit) {
    // M5EPD's textWidth() returns zero for TTF fonts; use drawString's advance.
    const int numberCenter = centerX - (FONT_LABEL + 3) / 2;
    setFontSize(size);
    canvas.setTextDatum(BC_DATUM);
    const int valueWidth = canvas.drawString(value, numberCenter, bottomY);
    setFontSize(FONT_LABEL);
    canvas.setTextDatum(BL_DATUM);
    canvas.drawString(unit, numberCenter + (valueWidth + 1) / 2 + 3,
                      bottomY - (size - FONT_LABEL) / 4);
}

static void drawForecastTemperature(int centerX, const char* label, bool available, int value) {
    setFontSize(FONT_LABEL);
    canvas.setTextDatum(TC_DATUM);
    canvas.drawString(label, centerX, WEATHER_TOP + 140);
    char text[12];
    if (available) snprintf(text, sizeof(text), "%d", value);
    else snprintf(text, sizeof(text), "--");
    drawWeatherValue(centerX, WEATHER_TOP + 224, FONT_FORECAST, text, "°C");
}

static void drawProbability(int centerX, int bottomY, int size, int probability) {
    char text[8];
    if (probability >= 0) snprintf(text, sizeof(text), "%d", probability);
    else snprintf(text, sizeof(text), "--");
    drawWeatherValue(centerX, bottomY, size, text, "%");
}

static void formatUpdated(char* text, size_t size, time_t updatedAt) {
    if (updatedAt == 0) {
        snprintf(text, size, "最終更新: --:--");
        return;
    }
    struct tm t;
    localtime_r(&updatedAt, &t);
    snprintf(text, size, "最終更新: %02d:%02d", t.tm_hour, t.tm_min);
}

static void drawWeather(const DisplayWeatherData& weather) {
    canvas.fillRect(MARGIN, WEATHER_TOP, SCREEN_W - 2 * MARGIN, 2, COL_BLACK);
    setFontSize(FONT_SECT);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString(weather.tomorrow ? "明日の天気" : "今日の天気", MARGIN, WEATHER_TOP + 12);
    // Two columns share a bottom row: temperatures left, four-hour rain right.
    drawWeatherIcon(90, WEATHER_TOP + 44, weather.icon);
    drawForecastTemperature(82, "最高", weather.hasMaxTemp, weather.maxTemp);
    drawForecastTemperature(204, "最低", weather.hasMinTemp, weather.minTemp);
    canvas.drawLine(270, WEATHER_TOP + 50, 270, WEATHER_TOP + 210, COL_GRAY_DIV);
    setFontSize(FONT_LABEL);
    canvas.setTextDatum(TC_DATUM);
    canvas.drawString(weather.tomorrow ? "明日の降水確率" : "今日の降水確率", 400, WEATHER_TOP + 18);
    drawProbability(400, WEATHER_TOP + 140, FONT_DAILY_RAIN, weather.probability);
    canvas.drawLine(400, WEATHER_TOP + 142, 400, WEATHER_TOP + 210, COL_GRAY_DIV);

    for (int i = 0; i < 2; ++i) {
        const int centerX = 342 + i * 116;
        setFontSize(FONT_LABEL);
        canvas.setTextDatum(TC_DATUM);
        canvas.drawString(weather.windowLabel[i], centerX, WEATHER_TOP + 140);
        drawProbability(centerX, WEATHER_TOP + 224, FONT_WINDOW_RAIN, weather.windowProbability[i]);
    }
    char updated[40];
    formatUpdated(updated, sizeof(updated), weather.updatedAt);
    setFontSize(FONT_UPDATE);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString("Open-Meteo.com", MARGIN, 938);
    canvas.setTextDatum(TR_DATUM);
    canvas.drawString(updated, SCREEN_W - MARGIN, 938);
}

static bool isDataFresh(const DisplaySensorData& data, time_t now) {
    if (!data.hasData || data.updateTimestamp == 0) return false;
    const time_t age = now - data.updateTimestamp;
    return age >= 0 && age <= DATA_STALE_SEC;
}

static void drawLastUpdated(int y, const DisplaySensorData& data) {
    setFontSize(FONT_UPDATE);
    canvas.setTextDatum(TR_DATUM);
    if (data.hasData && data.updateTimestamp != 0) {
        char buf[40];
        formatUpdated(buf, sizeof(buf), data.updateTimestamp);
        canvas.drawString(buf, SCREEN_W - MARGIN, y);
    }
}

void displayInit() {
    M5.EPD.SetRotation(90);
    M5.EPD.Clear(true);

    canvas.createCanvas(SCREEN_W, SCREEN_H);
    canvas.setTextColor(COL_BLACK, COL_WHITE);

    if (SPIFFS.begin(true)) {
        if (SPIFFS.exists(FONT_FILE)) {
            const bool inMemory = fontMemoryLoad(SPIFFS, FONT_FILE);
            if (inMemory) canvas.loadFont(FONT_FILE, fontMemory());
            else canvas.loadFont(FONT_FILE, SPIFFS);
            fontLoaded = true;
            Serial.printf("[Display] TTF font loaded from %s\n", inMemory ? "memory" : "SPIFFS (slow)");
        } else {
            Serial.println("[Display] Font not found in SPIFFS, using default");
        }
    }

    if (fontLoaded) {
        canvas.createRender(FONT_DATE, 128);
        canvas.createRender(FONT_BATT, 64);
        canvas.createRender(FONT_SECT, 128);
        canvas.createRender(FONT_TAG, 128);
        canvas.createRender(FONT_LABEL, 128);
        canvas.createRender(FONT_VALUE, 32);
        canvas.createRender(FONT_CO2VAL, 16);
        canvas.createRender(FONT_CO2LBL, 64);
        canvas.createRender(FONT_UNIT, 32);
        canvas.createRender(FONT_UPDATE, 64);
        canvas.createRender(FONT_FORECAST, 16);
        canvas.createRender(FONT_DAILY_RAIN, 16);
        if (FONT_WINDOW_RAIN != FONT_FORECAST) canvas.createRender(FONT_WINDOW_RAIN, 16);
        canvas.createRender(FONT_COMPACT, 16);
        canvas.createRender(FONT_TITLE, 64);
        canvas.createRender(FONT_ARTIST, 64);
    }
}

// ---------- Compact layout ----------

static void drawCompactValue(int x, int y, const char* label, const char* value, const char* unit) {
    setFontSize(FONT_TAG);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString(label, x, y);
    const int bottom = y + FONT_TAG + 6 + FONT_COMPACT;
    setFontSize(FONT_COMPACT);
    canvas.setTextDatum(BL_DATUM);
    const int width = canvas.drawString(value, x, bottom);
    setFontSize(FONT_LABEL);
    canvas.setTextDatum(BL_DATUM);
    canvas.drawString(unit, x + width + 4, bottom - 4);
}

static void drawCompactSensor(int top, const char* location, const char* tag,
                              const DisplaySensorData& data, bool showCO2, time_t nowEpoch) {
    setFontSize(FONT_LABEL);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString(location, MARGIN + 8, top);
    drawTagRight(SCREEN_W - MARGIN - 160, top - 6, tag);
    drawLastUpdated(top + 2, data);

    const int valueY = top + 36;
    const bool fresh = isDataFresh(data, nowEpoch);
    char text[12];
    if (showCO2) {
        if (fresh) snprintf(text, sizeof(text), "%d", data.co2);
        else snprintf(text, sizeof(text), "---");
        drawCompactValue(MARGIN + 8, valueY, "CO2濃度", text, "ppm");
        if (fresh) drawCO2Face(218, valueY + 48, 20, data.co2);
    }
    if (fresh) snprintf(text, sizeof(text), "%.1f", data.temperature);
    else snprintf(text, sizeof(text), "--.-");
    drawCompactValue(258, valueY, "気温", text, "°C");
    if (fresh) snprintf(text, sizeof(text), "%d", (int)data.humidity);
    else snprintf(text, sizeof(text), "--");
    drawCompactValue(408, valueY, "湿度", text, "%");
}

static void drawCompactWeather(const DisplayWeatherData& weather) {
    const int top = COMPACT_WEATHER_TOP;
    canvas.drawLine(MARGIN, top, SCREEN_W - MARGIN, top, COL_BLACK);
    setFontSize(FONT_LABEL);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString(weather.tomorrow ? "明日の天気" : "今日の天気", MARGIN + 8, top + 12);
    char text[40];
    formatUpdated(text, sizeof(text), weather.updatedAt);
    setFontSize(FONT_UPDATE);
    canvas.drawString("Open-Meteo.com", 180, top + 14);
    canvas.setTextDatum(TR_DATUM);
    canvas.drawString(text, SCREEN_W - MARGIN, top + 14);

    const int rowY = top + 52;
    drawWeatherIcon(MARGIN + 6, rowY - 6, weather.icon);
    if (weather.hasMaxTemp) snprintf(text, sizeof(text), "%d", weather.maxTemp);
    else snprintf(text, sizeof(text), "--");
    drawCompactValue(148, rowY, "最高", text, "°C");
    if (weather.hasMinTemp) snprintf(text, sizeof(text), "%d", weather.minTemp);
    else snprintf(text, sizeof(text), "--");
    drawCompactValue(258, rowY, "最低", text, "°C");
    if (weather.probability >= 0) snprintf(text, sizeof(text), "%d", weather.probability);
    else snprintf(text, sizeof(text), "--");
    drawCompactValue(408, rowY, "降水確率", text, "%");

    const int windowBottom = top + 192;
    setFontSize(FONT_LABEL);
    canvas.setTextDatum(BL_DATUM);
    canvas.drawString("降水", MARGIN + 8, windowBottom - 4);
    for (int i = 0; i < 2; ++i) {
        const int x = 100 + i * 208;
        setFontSize(FONT_LABEL);
        canvas.setTextDatum(BL_DATUM);
        int width = canvas.drawString(weather.windowLabel[i], x, windowBottom - 4);
        if (weather.windowProbability[i] >= 0) snprintf(text, sizeof(text), "%d", weather.windowProbability[i]);
        else snprintf(text, sizeof(text), "--");
        setFontSize(FONT_UNIT);
        canvas.setTextDatum(BL_DATUM);
        width += 10 + canvas.drawString(text, x + width + 10, windowBottom);
        setFontSize(FONT_LABEL);
        canvas.setTextDatum(BL_DATUM);
        canvas.drawString("%", x + width + 4, windowBottom - 3);
    }
}

// M5EPD's textWidth() returns zero for TTF fonts, so take the advance from drawString().
// This paints on the canvas; call it before anything that should stay visible.
static std::vector<std::string> fitToScreen(const std::string& text, int fontSize, size_t maxLines) {
    setFontSize(fontSize);
    canvas.setTextDatum(TL_DATUM);
    return fitText(textForDisplay(text), SCREEN_W - 2 * MARGIN - 16, maxLines,
                   [](const std::string& c) { return (int)canvas.drawString(c.c_str(), 0, 0); });
}

struct SongLines {
    std::vector<std::string> title;
    std::vector<std::string> artist;
    std::vector<std::string> album;
};

static void drawNowPlaying(const SongLines& song) {
    const int top = NOW_PLAYING_TOP;
    const int x = MARGIN + 8;
    canvas.fillRect(MARGIN, top, SCREEN_W - 2 * MARGIN, 4, COL_BLACK);
    // The bundled font has no music note.
    canvas.fillCircle(x + 5, top + 40, 5, COL_BLACK);
    canvas.fillCircle(x + 19, top + 37, 5, COL_BLACK);
    canvas.fillRect(x + 8, top + 22, 2, 18, COL_BLACK);
    canvas.fillRect(x + 22, top + 19, 2, 18, COL_BLACK);
    canvas.fillTriangle(x + 8, top + 22, x + 23, top + 19, x + 23, top + 24, COL_BLACK);
    canvas.fillTriangle(x + 8, top + 22, x + 8, top + 27, x + 23, top + 24, COL_BLACK);
    setFontSize(FONT_LABEL);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString("再生中", x + 36, top + 21);

    struct Block {
        const std::vector<std::string>& lines;
        int size;
        int pitch;
        int gap;  // Space above, except for the first block
    };
    const Block blocks[] = {
        {song.title, FONT_TITLE, 72, 0},
        {song.artist, FONT_ARTIST, 52, 20},
        {song.album, FONT_ALBUM, 44, 10},
    };
    int height = 0;
    for (const Block& block : blocks) {
        if (!block.lines.empty()) height += (int)block.lines.size() * block.pitch + block.gap;
    }
    const int areaTop = top + 56;
    int y = areaTop + (SCREEN_H - MARGIN - areaTop - height) / 2;
    for (const Block& block : blocks) {
        if (block.lines.empty()) continue;
        y += block.gap;
        setFontSize(block.size);
        canvas.setTextDatum(TL_DATUM);
        for (const std::string& line : block.lines) {
            canvas.drawString(line.c_str(), x, y);
            y += block.pitch;
        }
    }
}

static void drawHeader(time_t nowEpoch, int batteryPct) {
    struct tm t;
    localtime_r(&nowEpoch, &t);
    setFontSize(FONT_DATE);
    canvas.setTextDatum(TL_DATUM);
    char dateBuf[32];
    snprintf(dateBuf, sizeof(dateBuf), "%04d/%02d/%02d (%s)",
             t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, WEEKDAY_JP[t.tm_wday]);
    canvas.drawString(dateBuf, MARGIN, 20);

    setFontSize(FONT_BATT);
    canvas.setTextDatum(TR_DATUM);
    char battBuf[8];
    snprintf(battBuf, sizeof(battBuf), "%d%%", batteryPct);
    canvas.drawString(battBuf, SCREEN_W - MARGIN - 36, 24);
    drawBatteryIcon(SCREEN_W - MARGIN - 32, 26, batteryPct);

    int divY1 = 68;
    canvas.fillRect(MARGIN, divY1, SCREEN_W - MARGIN * 2, 4, COL_BLACK);
}

static void drawNormalLayout(const DisplaySensorData& co2, const DisplaySensorData& outdoor,
                             const DisplayWeatherData& weather, time_t nowEpoch) {
    // ========== CO2 Sensor Section ==========
    int secY = 100;

    setFontSize(FONT_SECT);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString(CO2_SENSOR_LOCATION, MARGIN + 8, secY);
    drawTagRight(SCREEN_W - MARGIN, secY - 2, "CO2センサー");

    int cardX = MARGIN;
    int cardY = 144;
    int cardW = SCREEN_W - MARGIN * 2;
    int cardH = 164;
    canvas.fillRoundRect(cardX, cardY, cardW, cardH, 10, COL_GRAY_BG);

    canvas.setTextColor(COL_BLACK, COL_GRAY_BG);
    setFontSize(FONT_CO2LBL);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString("CO2濃度", cardX + 20, cardY + 14);

    bool co2Fresh = isDataFresh(co2, nowEpoch);
    if (co2Fresh) {
        char co2Buf[8];
        snprintf(co2Buf, sizeof(co2Buf), "%d", co2.co2);
        setFontSize(FONT_CO2VAL);
        canvas.setTextDatum(BL_DATUM);
        int co2W = canvas.drawString(co2Buf, cardX + 60, cardY + cardH - 14);

        setFontSize(FONT_SECT);
        canvas.setTextDatum(BL_DATUM);
        canvas.drawString("ppm", cardX + 60 + co2W + 6, cardY + cardH - 20);

        drawCO2Face(cardX + cardW - 65, cardY + cardH / 2, 34, co2.co2);
    } else {
        setFontSize(FONT_VALUE);
        canvas.setTextDatum(BL_DATUM);
        int w = canvas.drawString("---", cardX + 60, cardY + cardH - 24);
        setFontSize(FONT_SECT);
        canvas.drawString("ppm", cardX + 60 + w + 6, cardY + cardH - 28);
    }

    canvas.setTextColor(COL_BLACK, COL_WHITE);

    int rowY = cardY + cardH + 20;
    int halfW = (SCREEN_W - MARGIN * 2) / 2;
    int divPad = 28;
    int divLineW = 3;

    int valH = FONT_LABEL + 8 + FONT_VALUE;

    {
        char buf[8];
        if (co2Fresh) snprintf(buf, sizeof(buf), "%.1f", co2.temperature);
        else snprintf(buf, sizeof(buf), "--.-");
        drawLabeledValue(MARGIN + 8, rowY, "気温", buf, "°C");
    }

    int divLineH = valH * 2 / 3;
    int divLineTop = rowY + (valH - divLineH) / 2;
    canvas.fillRect(MARGIN + halfW - divLineW / 2, divLineTop, divLineW, divLineH, COL_GRAY_DIV);

    {
        char buf[8];
        if (co2Fresh) snprintf(buf, sizeof(buf), "%d", (int)co2.humidity);
        else snprintf(buf, sizeof(buf), "--");
        drawLabeledValue(MARGIN + halfW + divPad, rowY, "湿度", buf, "%");
    }

    int updateY = rowY + valH + 12;
    drawLastUpdated(updateY, co2);

    // ========== Divider ==========
    int divY2 = 488;
    canvas.drawLine(MARGIN, divY2, SCREEN_W - MARGIN, divY2, COL_BLACK);

    // ========== Outdoor Section ==========
    int sec2Y = 512;

    setFontSize(FONT_SECT);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString(OUTDOOR_METER_LOCATION, MARGIN + 8, sec2Y);
    drawTagRight(SCREEN_W - MARGIN, sec2Y - 2, "防水温湿度計");

    int row2Y = 560;

    bool outdoorFresh = isDataFresh(outdoor, nowEpoch);
    {
        char buf[8];
        if (outdoorFresh) snprintf(buf, sizeof(buf), "%.1f", outdoor.temperature);
        else snprintf(buf, sizeof(buf), "--.-");
        drawLabeledValue(MARGIN + 8, row2Y, "気温", buf, "°C");
    }

    int divLine2Top = row2Y + (valH - divLineH) / 2;
    canvas.fillRect(MARGIN + halfW - divLineW / 2, divLine2Top, divLineW, divLineH, COL_GRAY_DIV);

    {
        char buf[8];
        if (outdoorFresh) snprintf(buf, sizeof(buf), "%d", (int)outdoor.humidity);
        else snprintf(buf, sizeof(buf), "--");
        drawLabeledValue(MARGIN + halfW + divPad, row2Y, "湿度", buf, "%");
    }

    int update2Y = row2Y + valH + 12;
    drawLastUpdated(update2Y, outdoor);

    drawWeather(weather);
}

void displayDraw(const DisplaySensorData& co2, const DisplaySensorData& outdoor,
                 const DisplayWeatherData& weather, const NowPlaying& nowPlaying,
                 time_t nowEpoch, int batteryPct) {
    static bool wasPlaying = false;
    static int partialRefreshes = FULL_REFRESH_EVERY;

    canvas.setTextColor(COL_BLACK, COL_WHITE);
    SongLines song;
    if (nowPlaying.playing) {
        song.title = fitToScreen(nowPlaying.title, FONT_TITLE, 2);
        song.artist = fitToScreen(nowPlaying.artist, FONT_ARTIST, 1);
        song.album = fitToScreen(nowPlaying.album, FONT_ALBUM, 1);
    }

    canvas.fillCanvas(COL_WHITE);
    drawHeader(nowEpoch, batteryPct);
    if (nowPlaying.playing) {
        drawCompactSensor(COMPACT_CO2_TOP, CO2_SENSOR_LOCATION, "CO2センサー", co2, true, nowEpoch);
        canvas.drawLine(MARGIN, COMPACT_OUTDOOR_TOP - 14, SCREEN_W - MARGIN, COMPACT_OUTDOOR_TOP - 14, COL_BLACK);
        drawCompactSensor(COMPACT_OUTDOOR_TOP, OUTDOOR_METER_LOCATION, "防水温湿度計", outdoor, false, nowEpoch);
        drawCompactWeather(weather);
        drawNowPlaying(song);
    } else {
        drawNormalLayout(co2, outdoor, weather, nowEpoch);
    }

    const bool full = nowPlaying.playing != wasPlaying || partialRefreshes >= FULL_REFRESH_EVERY;
    canvas.pushCanvas(0, 0, full ? UPDATE_MODE_GC16 : UPDATE_MODE_GL16);
    partialRefreshes = full ? 0 : partialRefreshes + 1;
    wasPlaying = nowPlaying.playing;
}

#ifdef DEBUG_CONSOLE
// Run-length encoded 4-bit pixels: "#F <offset> <value><count>..." in hexadecimal.
void displayDumpFrame() {
    const uint8_t* frame = static_cast<const uint8_t*>(canvas.frameBuffer());
    const size_t size = SCREEN_W * SCREEN_H / 2;
    size_t offset = 0;
    Serial.printf("#BEGIN %d %d\n", SCREEN_W, SCREEN_H);
    while (offset < size) {
        String line = "#F " + String(offset, HEX) + " ";
        for (int run = 0; run < 50 && offset < size; ++run) {
            size_t count = 1;
            while (count < 255 && offset + count < size && frame[offset + count] == frame[offset]) ++count;
            char pair[5];
            snprintf(pair, sizeof(pair), "%02X%02X", frame[offset], (unsigned)count);
            line += pair;
            offset += count;
        }
        Serial.println(line);
    }
    Serial.println("#END");
}
#endif
