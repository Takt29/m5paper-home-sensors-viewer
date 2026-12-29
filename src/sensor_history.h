#pragma once

#include <stdint.h>
#include <time.h>
#include <vector>

// Recent sensor readings, kept in memory only. No hardware or network dependency.

constexpr int CO2_HISTORY_SEC = 6 * 3600;

enum class Co2Trend { Unknown, Falling, Steady, Rising };

struct GraphPoint {
    int x;
    int y;           // 0 is the top
    bool connected;  // False after a gap in reception: do not draw a line from the previous point.
};

struct Co2Graph {
    std::vector<GraphPoint> points;  // Oldest first
    int guideY;
};

class Co2History {
public:
    void add(time_t receivedAt, uint16_t ppm);
    // Compares the last 10 minutes with about half an hour ago. Unknown if either is missing.
    Co2Trend trend(time_t now) const;
    // Fits the last 6 hours into width x height. guidePpm is always inside the scale.
    Co2Graph graph(time_t now, int width, int height, int guidePpm) const;

private:
    struct Sample {
        time_t time;
        uint16_t ppm;
    };
    std::vector<Sample> samples_;  // Oldest first
};

// Lowest and highest value received since midnight in Japan.
class DailyRange {
public:
    void add(time_t receivedAt, float value);
    // False if nothing has been received today.
    bool get(time_t now, float& low, float& high) const;

private:
    bool hasData_ = false;
    time_t day_ = 0;
    float low_ = 0;
    float high_ = 0;
};
