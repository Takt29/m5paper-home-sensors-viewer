#include "display.h"
#include "config.h"
#include "font_memory.h"
#include "frame_diff.h"
#include "text_layout.h"
#include <SPIFFS.h>
#include <time.h>
#include <algorithm>

static M5EPD_Canvas canvas(&M5.EPD);
static bool fontLoaded = false;

static const char* WEEKDAY_JP[] = {"日", "月", "火", "水", "木", "金", "土"};

static const int SCREEN_W = 540;
static const int SCREEN_H = 960;
static const int MARGIN = 24;
static const int TEXT_X = MARGIN + 8;
static const int RIGHT = SCREEN_W - MARGIN;

static const char FONT_FILE[] = "/GenSenRoundedJP-R.ttf";
static const int FONT_WINDOW  = 18;  // Four-hour rain while a song is playing
static const int FONT_NOTE    = 20;
static const int FONT_LABEL   = 24;
static const int FONT_SECT    = 32;
static const int FONT_UNIT    = 36;
static const int FONT_STATE   = 44;
static const int FONT_SMALL_VALUE = 48;
static const int FONT_FORECAST = 52;
static const int FONT_VALUE   = 80;
static const int FONT_DAILY_RAIN = 84;
static const int FONT_CO2VAL  = 104;
static const int FONT_TITLE   = FONT_SMALL_VALUE;
static const int FONT_ARTIST  = FONT_SECT;
static const int FONT_ALBUM   = FONT_LABEL;

// The room section above LOWER_TOP is the same whether or not a song is playing.
static const int CARD_TOP        = 126;
static const int CARD_H          = 226;
static const int LOWER_TOP       = 496;
static const int NOW_PLAYING_TOP = 694;
static const int WEATHER_TOP     = 716;

// The forecast is fetched hourly; show its age only when that keeps failing.
static const int WEATHER_LATE_SEC = 2 * 3600;

static const int COL_BLACK = 15;
static const int COL_WHITE = 0;
static const int COL_GRAY_DIV = 6;

enum class Align { Left, Right };

static void setFontSize(int size) {
    canvas.setTextSize(size);
    // M5EPD resets these margins on every size change, including the same size.
    // Keep each text background within its own row so it cannot erase labels.
    canvas.setTextFillMargin(0, 0, 0, 0);
}

// Returns the width. x is the left or right edge, depending on align.
static int drawText(const char* text, int x, int baseline, int size, Align align = Align::Left) {
    setFontSize(size);
    canvas.setTextDatum(align == Align::Left ? TL_DATUM : TR_DATUM);
    // M5EPD puts the bottom of "g", a quarter of the size below the baseline in the bundled
    // font, at the bottom of the text box.
    return canvas.drawString(text, x, baseline - (size - (size + 3) / 4));
}

static void drawBoxedNote(int rightX, int baseline, const char* text) {
    const int padding = 12;
    const int width = drawText(text, rightX - padding, baseline, FONT_LABEL, Align::Right) + padding * 2;
    canvas.drawRoundRect(rightX - width, baseline - 28, width, 38, 8, COL_BLACK);
}

static void drawThickLine(int x0, int y0, int x1, int y1, int color) {
    const int steps = std::max(1, std::max(abs(x1 - x0), abs(y1 - y0)));
    for (int i = 0; i <= steps; ++i) {
        canvas.fillCircle(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps, 2, color);
    }
}

// ---------- Weather icons ----------

// Icons are designed on a 96 x 96 grid.
struct IconScale {
    int size;
    int operator()(int length) const { return (length * size + 48) / 96; }
};

static void drawSun(int cx, int cy, int radius, IconScale px) {
    for (int d = 0; d < px(4); ++d) canvas.drawCircle(cx, cy, px(radius) - d, COL_BLACK);
    const int inner = px(radius + 6);
    const int outer = px(radius + 14);
    const int width = px(3);
    for (int d = -(width / 2); d < width - width / 2; ++d) {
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

static void drawCloud(int x, int y, IconScale px) {
    // Paint the silhouette, then its inset, so the lobes share one outline.
    for (int inset : {0, px(4)}) {
        const int color = inset == 0 ? COL_BLACK : COL_WHITE;
        canvas.fillCircle(x + px(25), y + px(41), px(19) - inset, color);
        canvas.fillCircle(x + px(47), y + px(30), px(25) - inset, color);
        canvas.fillCircle(x + px(71), y + px(42), px(18) - inset, color);
        canvas.fillRect(x + px(25), y + px(38), px(47), px(22) - inset, color);
    }
}

static void drawWeatherIcon(int x, int y, int size, WeatherIcon icon) {
    const IconScale px = {size};
    if (icon == WeatherIcon::Unknown) {
        setFontSize(size < 96 ? FONT_UNIT : FONT_FORECAST);
        canvas.setTextDatum(CC_DATUM);
        canvas.drawString("--", x + px(48), y + px(48));
        return;
    }
    if (icon == WeatherIcon::Sun) {
        drawSun(x + px(48), y + px(48), 24, px);
        return;
    }
    if (icon == WeatherIcon::PartlyCloudy) drawSun(x + px(25), y + px(26), 12, px);
    drawCloud(x, y + px(icon == WeatherIcon::PartlyCloudy ? 14 : 4), px);
    if (icon == WeatherIcon::Rain) {
        for (int dx : {26, 48, 70}) canvas.fillRoundRect(x + px(dx), y + px(71), px(5), px(20), px(2), COL_BLACK);
    } else if (icon == WeatherIcon::Snow) {
        for (int dx : {26, 48, 70}) {
            canvas.fillRect(x + px(dx - 1), y + px(73), px(3), px(15), COL_BLACK);
            canvas.fillRect(x + px(dx - 7), y + px(79), px(15), px(3), COL_BLACK);
            canvas.drawLine(x + px(dx - 5), y + px(75), x + px(dx + 5), y + px(85), COL_BLACK);
            canvas.drawLine(x + px(dx - 5), y + px(85), x + px(dx + 5), y + px(75), COL_BLACK);
        }
    } else if (icon == WeatherIcon::Fog) {
        canvas.fillRoundRect(x + px(12), y + px(73), px(72), px(4), px(2), COL_BLACK);
        canvas.fillRoundRect(x + px(20), y + px(85), px(56), px(4), px(2), COL_BLACK);
    } else if (icon == WeatherIcon::Thunder) {
        canvas.fillTriangle(x + px(49), y + px(67), x + px(35), y + px(82), x + px(53), y + px(82), COL_BLACK);
        canvas.fillTriangle(x + px(43), y + px(78), x + px(61), y + px(78), x + px(43), y + px(96), COL_BLACK);
    }
}

// ---------- Forecast, normal layout ----------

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

static void formatProbability(char* text, size_t size, int probability) {
    if (probability >= 0) snprintf(text, size, "%d", probability);
    else snprintf(text, size, "--");
}

static void drawProbability(int centerX, int bottomY, int size, int probability) {
    char text[8];
    formatProbability(text, sizeof(text), probability);
    drawWeatherValue(centerX, bottomY, size, text, "%");
}

static void drawWeather(const DisplayWeatherData& weather, time_t now) {
    canvas.fillRect(MARGIN, WEATHER_TOP, SCREEN_W - 2 * MARGIN, 2, COL_BLACK);
    setFontSize(FONT_SECT);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString(weather.tomorrow ? "明日の天気" : "今日の天気", TEXT_X, WEATHER_TOP + 12);
    // Two columns share a bottom row: temperatures left, four-hour rain right.
    drawWeatherIcon(90, WEATHER_TOP + 44, 96, weather.icon);
    drawForecastTemperature(82, "最高", weather.hasMaxTemp, weather.maxTemp);
    drawForecastTemperature(204, "最低", weather.hasMinTemp, weather.minTemp);
    canvas.drawLine(270, WEATHER_TOP + 50, 270, WEATHER_TOP + 210, COL_GRAY_DIV);
    setFontSize(FONT_LABEL);
    canvas.setTextDatum(TC_DATUM);
    canvas.drawString("降水確率", 400, WEATHER_TOP + 18);
    drawProbability(400, WEATHER_TOP + 140, FONT_DAILY_RAIN, weather.probability);
    canvas.drawLine(400, WEATHER_TOP + 142, 400, WEATHER_TOP + 210, COL_GRAY_DIV);

    for (int i = 0; i < 2; ++i) {
        const int centerX = 342 + i * 116;
        setFontSize(FONT_LABEL);
        canvas.setTextDatum(TC_DATUM);
        canvas.drawString(weather.windowLabel[i], centerX, WEATHER_TOP + 140);
        drawProbability(centerX, WEATHER_TOP + 224, FONT_FORECAST, weather.windowProbability[i]);
    }
    setFontSize(FONT_NOTE);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString("Open-Meteo.com", MARGIN, 938);
    if (weather.updatedAt != 0 && now - weather.updatedAt > WEATHER_LATE_SEC) {
        struct tm t;
        localtime_r(&weather.updatedAt, &t);
        char updated[40];
        snprintf(updated, sizeof(updated), "最終更新: %02d:%02d", t.tm_hour, t.tm_min);
        canvas.setTextDatum(TR_DATUM);
        canvas.drawString(updated, RIGHT, 938);
    }
}

// ---------- Sensors ----------

static bool isDataFresh(const DisplaySensorData& data, time_t now) {
    if (!data.hasData || data.updateTimestamp == 0) return false;
    const time_t age = now - data.updateTimestamp;
    return age >= 0 && age <= DATA_STALE_SEC;
}

// Says since when a sensor whose values are hidden has been silent.
static void formatSilence(char* text, size_t size, const DisplaySensorData& data, time_t now) {
    if (!data.hasData || data.updateTimestamp == 0) {
        snprintf(text, size, "受信なし");
        return;
    }
    struct tm last, today;
    localtime_r(&data.updateTimestamp, &last);
    localtime_r(&now, &today);
    if (last.tm_year == today.tm_year && last.tm_yday == today.tm_yday) {
        snprintf(text, size, "%02d:%02dから受信なし", last.tm_hour, last.tm_min);
    } else {
        snprintf(text, size, "%d/%dから受信なし", last.tm_mon + 1, last.tm_mday);
    }
}

struct SensorText {
    char temperature[12];
    char humidity[8];
};

static SensorText formatSensor(const DisplaySensorData& data, bool fresh) {
    SensorText text;
    snprintf(text.temperature, sizeof(text.temperature), "--.-");
    snprintf(text.humidity, sizeof(text.humidity), "--");
    if (fresh) {
        snprintf(text.temperature, sizeof(text.temperature), "%.1f", data.temperature);
        snprintf(text.humidity, sizeof(text.humidity), "%d", (int)data.humidity);
    }
    return text;
}

static bool formatRange(char* text, size_t size, const DailyRange& range, time_t now) {
    float low, high;
    if (!range.get(now, low, high)) return false;
    snprintf(text, size, "今日 %.1f〜%.1f°C", low, high);
    return true;
}

static void drawLargeSensorRow(int labelBaseline, const SensorText& text) {
    const int valueBaseline = labelBaseline + 80;
    drawText("気温", TEXT_X, labelBaseline, FONT_LABEL);
    int width = drawText(text.temperature, TEXT_X, valueBaseline, FONT_VALUE);
    drawText("°C", TEXT_X + width + 4, valueBaseline, FONT_UNIT);
    canvas.fillRect(268, labelBaseline - 6, 3, 75, COL_GRAY_DIV);
    drawText("湿度", 322, labelBaseline, FONT_LABEL);
    width = drawText(text.humidity, 322, valueBaseline, FONT_VALUE);
    drawText("%", 322 + width + 4, valueBaseline, FONT_UNIT);
}

static bool needsVentilation(const DisplaySensorData& co2, time_t now) {
    return isDataFresh(co2, now) && co2.co2 > CO2_WARNING;
}

static void drawCO2Graph(const Co2History& history, time_t now, int ink) {
    const int left = MARGIN + 20;
    const int top = CARD_TOP + 152;
    const Co2Graph graph = history.graph(now, SCREEN_W - 2 * left, 64, CO2_GOOD);
    for (int x = left; x < SCREEN_W - left; x += 12) {
        canvas.fillRect(x, top + graph.guideY, 6, 2, COL_GRAY_DIV);
    }
    for (size_t i = 0; i < graph.points.size(); ++i) {
        const GraphPoint& to = graph.points[i];
        const GraphPoint& from = to.connected ? graph.points[i - 1] : to;
        drawThickLine(left + from.x, top + from.y, left + to.x, top + to.y, ink);
    }
}

static void drawCO2Card(const DisplaySensorData& co2, const Co2History& history, time_t now) {
    const bool fresh = isDataFresh(co2, now);
    const bool alert = needsVentilation(co2, now);
    const int ink = alert ? COL_WHITE : COL_BLACK;
    const int width = SCREEN_W - 2 * MARGIN;
    if (alert) {
        canvas.fillRoundRect(MARGIN, CARD_TOP, width, CARD_H, 10, COL_BLACK);
    } else {
        canvas.drawRoundRect(MARGIN, CARD_TOP, width, CARD_H, 10, COL_BLACK);
        canvas.drawRoundRect(MARGIN + 1, CARD_TOP + 1, width - 2, CARD_H - 2, 9, COL_BLACK);
    }
    canvas.setTextColor(ink, alert ? COL_BLACK : COL_WHITE);

    const int left = MARGIN + 20;
    const int right = RIGHT - 20;
    const int baseline = CARD_TOP + 134;
    char text[8] = "---";
    if (fresh) snprintf(text, sizeof(text), "%d", co2.co2);
    drawText("CO2濃度", left, CARD_TOP + 34, FONT_LABEL);
    const int valueWidth = drawText(text, left, baseline, FONT_CO2VAL);
    drawText("ppm", left + valueWidth + 8, baseline, FONT_SECT);
    if (fresh) {
        const char* state = alert ? "換気" : co2.co2 > CO2_GOOD ? "注意" : "良好";
        drawText(state, right, CARD_TOP + 86, FONT_STATE, Align::Right);
        const Co2Trend trend = history.trend(now);
        if (trend != Co2Trend::Unknown) {
            drawText(trend == Co2Trend::Rising ? "↑ 上昇中" : trend == Co2Trend::Falling ? "↓ 下降中" : "→ 横ばい",
                     right, CARD_TOP + 130, FONT_LABEL, Align::Right);
        }
    }
    drawCO2Graph(history, now, ink);
    canvas.setTextColor(COL_BLACK, COL_WHITE);
}

static void drawRoom(const DisplaySensorData& co2, const Co2History& history, time_t now) {
    const bool fresh = isDataFresh(co2, now);
    drawText(CO2_SENSOR_LOCATION, TEXT_X, 112, FONT_SECT);
    if (!fresh) {
        char note[40];
        formatSilence(note, sizeof(note), co2, now);
        drawBoxedNote(RIGHT, 110, note);
    }
    drawCO2Card(co2, history, now);
    drawLargeSensorRow(394, formatSensor(co2, fresh));
    canvas.fillRect(MARGIN, LOWER_TOP, SCREEN_W - 2 * MARGIN, 1, COL_BLACK);
}

// ---------- Lower half, normal layout ----------

static void drawOutdoor(const DisplaySensorData& outdoor, const DailyRange& range, time_t now) {
    const bool fresh = isDataFresh(outdoor, now);
    char note[40];
    drawText(OUTDOOR_METER_LOCATION, TEXT_X, 542, FONT_SECT);
    if (!fresh) {
        formatSilence(note, sizeof(note), outdoor, now);
        drawBoxedNote(RIGHT, 540, note);
    } else if (formatRange(note, sizeof(note), range, now)) {
        drawText(note, RIGHT, 540, FONT_LABEL, Align::Right);
    }
    drawLargeSensorRow(584, formatSensor(outdoor, fresh));
}

// ---------- Lower half, while a song is playing ----------

static void drawSmallValue(int x, int baseline, const char* label, const char* value, const char* unit) {
    drawText(label, x, baseline, FONT_LABEL);
    const int width = drawText(value, x + 56, baseline, FONT_SMALL_VALUE);
    drawText(unit, x + 56 + width + 3, baseline, FONT_LABEL);
}

static void drawOutdoorAndWeather(const DisplaySensorData& outdoor, const DailyRange& range,
                                  const DisplayWeatherData& weather, time_t now) {
    const int row1 = 597;
    const int row2 = 648;
    const int row3 = 680;
    const bool fresh = isDataFresh(outdoor, now);
    const SensorText sensor = formatSensor(outdoor, fresh);
    char text[40];
    drawText(OUTDOOR_METER_LOCATION, TEXT_X, 542, FONT_SECT);
    drawSmallValue(TEXT_X, row1, "気温", sensor.temperature, "°C");
    drawSmallValue(TEXT_X, row2, "湿度", sensor.humidity, "%");
    if (!fresh) {
        formatSilence(text, sizeof(text), outdoor, now);
        drawText(text, TEXT_X, row3, FONT_NOTE);
    } else if (formatRange(text, sizeof(text), range, now)) {
        drawText(text, TEXT_X, row3, FONT_NOTE);
    }

    canvas.drawLine(262, LOWER_TOP + 18, 262, NOW_PLAYING_TOP - 14, COL_GRAY_DIV);

    const int x = 280;
    drawText(weather.tomorrow ? "明日の天気" : "今日の天気", x, 542, FONT_SECT);
    drawWeatherIcon(x - 2, row1 - 40, 48, weather.icon);
    char high[12] = "--";
    char low[12] = "--";
    if (weather.hasMaxTemp) snprintf(high, sizeof(high), "%d", weather.maxTemp);
    if (weather.hasMinTemp) snprintf(low, sizeof(low), "%d", weather.minTemp);
    snprintf(text, sizeof(text), "%s/%s°", high, low);
    drawText(text, x + 56, row1, FONT_STATE);
    formatProbability(text, sizeof(text), weather.probability);
    drawSmallValue(x, row2, "降水", text, "%");
    for (int i = 0; i < 2; ++i) {
        char probability[8];
        formatProbability(probability, sizeof(probability), weather.windowProbability[i]);
        snprintf(text, sizeof(text), "%s %s%%", weather.windowLabel[i], probability);
        drawText(text, i == 0 ? x : RIGHT, row3, FONT_WINDOW, i == 0 ? Align::Left : Align::Right);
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
    canvas.fillRect(MARGIN, NOW_PLAYING_TOP, SCREEN_W - 2 * MARGIN, 4, COL_BLACK);
    int y = NOW_PLAYING_TOP + 62;
    for (const std::string& line : song.title) {
        drawText(line.c_str(), TEXT_X, y, FONT_TITLE);
        y += 60;
    }
    y -= 4;
    for (const std::string& line : song.artist) {
        drawText(line.c_str(), TEXT_X, y, FONT_ARTIST);
        y += 39;
    }
    for (const std::string& line : song.album) drawText(line.c_str(), TEXT_X, y, FONT_ALBUM);
    drawText("天気: Open-Meteo.com", RIGHT, 950, FONT_NOTE, Align::Right);
}

static void drawHeader(time_t now) {
    struct tm t;
    localtime_r(&now, &t);
    char date[32];
    snprintf(date, sizeof(date), "%d/%d (%s)", t.tm_mon + 1, t.tm_mday, WEEKDAY_JP[t.tm_wday]);
    drawText(date, MARGIN, 52, FONT_UNIT);
    canvas.fillRect(MARGIN, 68, SCREEN_W - MARGIN * 2, 4, COL_BLACK);
}

static FrameDiff& frameDiff() {
    static FrameDiff diff(SCREEN_W, SCREEN_H);  // Created late: it needs PSRAM.
    return diff;
}

// Sends and refreshes only the parts of the canvas that differ from the screen.
static void refreshScreen(bool playing, bool alert, time_t now) {
    static bool wasPlaying = false;
    static bool wasAlert = false;
    static int lastDay = -1;
    FrameDiff& diff = frameDiff();
    struct tm t;
    localtime_r(&now, &t);
    // Repaint everything once a day, in case the panel no longer matches what was sent.
    if (t.tm_yday != lastDay) diff.flashAll();
    if (playing != wasPlaying) diff.flash(LOWER_TOP, SCREEN_H - LOWER_TOP);
    if (alert != wasAlert) diff.flash(CARD_TOP, CARD_H);
    lastDay = t.tm_yday;
    wasPlaying = playing;
    wasAlert = alert;

    const uint32_t startedAt = millis();
    const std::vector<FrameRegion> regions = diff.update(static_cast<const uint8_t*>(canvas.frameBuffer()));
    const uint32_t comparedAt = millis();
    bool ok = true;
    for (const FrameRegion& r : regions) {
        ok = M5.EPD.WritePartGram4bpp(r.x, r.y, r.width, r.height, diff.pixels(r).data()) == M5EPD_OK && ok;
    }
    const uint32_t sentAt = millis();
    for (const FrameRegion& r : regions) {
        ok = M5.EPD.UpdateArea(r.x, r.y, r.width, r.height,
                               r.flash ? UPDATE_MODE_GC16 : UPDATE_MODE_GL16) == M5EPD_OK && ok;
        Serial.printf("[Display] %s (%d, %d) %d x %d\n", r.flash ? "Flash" : "Refresh", r.x, r.y, r.width, r.height);
    }
    Serial.printf("[Display] Compared in %lu ms, sent in %lu ms, refresh queued in %lu ms\n",
                  (unsigned long)(comparedAt - startedAt), (unsigned long)(sentAt - comparedAt),
                  (unsigned long)(millis() - sentAt));
    if (!ok) {
        Serial.println("[Display] Transfer failed; will repaint everything next time");
        diff.flashAll();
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
        // Each size once, with the number of glyphs to keep rendered.
        canvas.createRender(FONT_WINDOW, 32);
        canvas.createRender(FONT_NOTE, 64);
        canvas.createRender(FONT_LABEL, 128);
        canvas.createRender(FONT_SECT, 128);
        canvas.createRender(FONT_UNIT, 32);
        canvas.createRender(FONT_STATE, 32);
        canvas.createRender(FONT_SMALL_VALUE, 64);
        canvas.createRender(FONT_FORECAST, 16);
        canvas.createRender(FONT_VALUE, 32);
        canvas.createRender(FONT_DAILY_RAIN, 16);
        canvas.createRender(FONT_CO2VAL, 16);
    }
}

void displayDraw(const ScreenData& data, time_t now) {
    const bool playing = data.nowPlaying.playing;
    canvas.setTextColor(COL_BLACK, COL_WHITE);
    SongLines song;
    if (playing) {
        song.title = fitToScreen(data.nowPlaying.title, FONT_TITLE, 2);
        song.artist = fitToScreen(data.nowPlaying.artist, FONT_ARTIST, 1);
        song.album = fitToScreen(data.nowPlaying.album, FONT_ALBUM, 1);
    }

    canvas.fillCanvas(COL_WHITE);
    drawHeader(now);
    drawRoom(data.co2, data.co2History, now);
    if (playing) {
        drawOutdoorAndWeather(data.outdoor, data.outdoorRange, data.weather, now);
        drawNowPlaying(song);
    } else {
        drawOutdoor(data.outdoor, data.outdoorRange, now);
        drawWeather(data.weather, now);
    }
    refreshScreen(playing, needsVentilation(data.co2, now), now);
}

#ifdef DEBUG_CONSOLE
// Run-length encoded 4-bit pixels: "#F <offset> <value><count>..." in hexadecimal.
void displayDumpFrame() {
    // What was sent to the panel, not the canvas, so that a missed change is visible.
    const std::vector<uint8_t>& frame = frameDiff().panel();
    const size_t size = frame.size();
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
