#include "sensor_history.h"
#include <algorithm>

namespace {
constexpr int MINUTE = 60;
constexpr int TREND_PPM = 50;                // Smaller differences are sensor noise.
constexpr int CONNECT_SEC = 30 * MINUTE;     // Same age at which a value is hidden as stale
constexpr int SCALE_LOW = 400;               // Outdoor air
constexpr int SCALE_HIGH = 1200;

time_t dayInJapan(time_t time) {
    return (time + 9 * 3600) / 86400;
}
}  // namespace

void Co2History::add(time_t receivedAt, uint16_t ppm) {
    // Also drops readings from the future, left over when the clock is set back.
    while (!samples_.empty() && samples_.back().time >= receivedAt) samples_.pop_back();
    const auto kept = std::find_if(samples_.begin(), samples_.end(), [receivedAt](const Sample& s) {
        return receivedAt - s.time <= CO2_HISTORY_SEC;
    });
    samples_.erase(samples_.begin(), kept);
    samples_.push_back({receivedAt, ppm});
}

Co2Trend Co2History::trend(time_t now) const {
    const auto average = [&](int minAge, int maxAge, int& result) {
        long sum = 0;
        int count = 0;
        for (const Sample& s : samples_) {
            const time_t age = now - s.time;
            if (age < minAge || age > maxAge) continue;
            sum += s.ppm;
            ++count;
        }
        if (count > 0) result = static_cast<int>(sum / count);
        return count > 0;
    };
    int recent, past;
    if (!average(0, 10 * MINUTE, recent) || !average(20 * MINUTE, 40 * MINUTE, past)) return Co2Trend::Unknown;
    if (recent - past >= TREND_PPM) return Co2Trend::Rising;
    if (past - recent >= TREND_PPM) return Co2Trend::Falling;
    return Co2Trend::Steady;
}

Co2Graph Co2History::graph(time_t now, int width, int height, int guidePpm) const {
    std::vector<Sample> shown;
    int low = std::min(SCALE_LOW, guidePpm);
    int high = std::max(SCALE_HIGH, guidePpm);
    for (const Sample& s : samples_) {
        const time_t age = now - s.time;
        if (age < 0 || age > CO2_HISTORY_SEC) continue;
        shown.push_back(s);
        low = std::min<int>(low, s.ppm);
        high = std::max<int>(high, s.ppm);
    }
    const auto toY = [&](int ppm) { return (high - ppm) * (height - 1) / (high - low); };

    Co2Graph graph;
    graph.guideY = toY(guidePpm);
    for (size_t i = 0; i < shown.size(); ++i) {
        const int elapsed = static_cast<int>(CO2_HISTORY_SEC - (now - shown[i].time));
        graph.points.push_back({elapsed * (width - 1) / CO2_HISTORY_SEC, toY(shown[i].ppm),
                                i > 0 && shown[i].time - shown[i - 1].time <= CONNECT_SEC});
    }
    return graph;
}

void DailyRange::add(time_t receivedAt, float value) {
    const time_t day = dayInJapan(receivedAt);
    if (!hasData_ || day != day_) low_ = high_ = value;
    low_ = std::min(low_, value);
    high_ = std::max(high_, value);
    day_ = day;
    hasData_ = true;
}

bool DailyRange::get(time_t now, float& low, float& high) const {
    if (!hasData_ || dayInJapan(now) != day_) return false;
    low = low_;
    high = high_;
    return true;
}
