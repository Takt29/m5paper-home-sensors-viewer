#include <unity.h>
#include "sensor_history.h"

void setUp() {}
void tearDown() {}

static const time_t MINUTE = 60;
static const time_t HOUR = 3600;
static const time_t NOW = 1798522500;  // 2026-12-29 14:35 JST
static const time_t MIDNIGHT = NOW - 14 * HOUR - 35 * MINUTE;

// One reading every 5 minutes, the last one at NOW.
static Co2History every5Minutes(const std::vector<int>& values) {
    Co2History history;
    const int count = static_cast<int>(values.size());
    for (int i = 0; i < count; ++i) {
        history.add(NOW - (count - 1 - i) * 5 * MINUTE, static_cast<uint16_t>(values[i]));
    }
    return history;
}

static void assertTrend(Co2Trend expected, const Co2History& history, time_t now = NOW) {
    TEST_ASSERT_EQUAL(static_cast<int>(expected), static_cast<int>(history.trend(now)));
}

// ---------- Trend ----------

static void trend_needs_readings_from_half_an_hour_ago() {
    assertTrend(Co2Trend::Unknown, Co2History());
    assertTrend(Co2Trend::Unknown, every5Minutes({700}));
    assertTrend(Co2Trend::Unknown, every5Minutes({700, 800, 900, 1000}));
}

static void trend_follows_a_steady_change() {
    assertTrend(Co2Trend::Rising, every5Minutes({700, 720, 740, 760, 780, 800, 820}));
    assertTrend(Co2Trend::Falling, every5Minutes({820, 800, 780, 760, 740, 720, 700}));
}

static void trend_ignores_small_fluctuations() {
    assertTrend(Co2Trend::Steady, every5Minutes({700, 700, 700, 700, 700, 700, 700}));
    assertTrend(Co2Trend::Steady, every5Minutes({700, 730, 690, 720, 700, 735, 710}));
    // One outlier among three recent readings
    assertTrend(Co2Trend::Steady, every5Minutes({700, 700, 700, 700, 700, 700, 800}));
}

static void trend_reacts_to_an_opened_window() {
    assertTrend(Co2Trend::Falling, every5Minutes({1600, 1600, 1600, 1600, 1600, 1600, 1200}));
}

static void trend_is_unknown_when_reception_stops() {
    const Co2History history = every5Minutes({700, 720, 740, 760, 780, 800, 820});
    assertTrend(Co2Trend::Rising, history, NOW + 9 * MINUTE);
    assertTrend(Co2Trend::Unknown, history, NOW + 11 * MINUTE);
}

// ---------- Graph ----------

static void graph_is_empty_without_readings() {
    const Co2Graph graph = Co2History().graph(NOW, 453, 81, 1000);
    TEST_ASSERT_EQUAL(0, graph.points.size());
    // 1000 on the default scale of 400..1200
    TEST_ASSERT_EQUAL(20, graph.guideY);
}

static void graph_spans_six_hours() {
    Co2History history;
    history.add(NOW - 6 * HOUR, 400);
    history.add(NOW - 3 * HOUR, 800);
    history.add(NOW, 1200);
    const Co2Graph graph = history.graph(NOW, 453, 67, 1000);
    TEST_ASSERT_EQUAL(3, graph.points.size());
    TEST_ASSERT_EQUAL(0, graph.points[0].x);
    TEST_ASSERT_EQUAL(66, graph.points[0].y);
    TEST_ASSERT_EQUAL(226, graph.points[1].x);
    TEST_ASSERT_EQUAL(33, graph.points[1].y);
    TEST_ASSERT_EQUAL(452, graph.points[2].x);
    TEST_ASSERT_EQUAL(0, graph.points[2].y);
}

static void graph_drops_readings_older_than_six_hours() {
    Co2History history;
    history.add(NOW - 6 * HOUR - 1, 3000);
    history.add(NOW, 800);
    const Co2Graph graph = history.graph(NOW, 453, 67, 1000);
    TEST_ASSERT_EQUAL(1, graph.points.size());
    TEST_ASSERT_EQUAL(33, graph.points[0].y);  // The old peak does not affect the scale.
    TEST_ASSERT_EQUAL(0, history.graph(NOW + 6 * HOUR + 1, 453, 67, 1000).points.size());
}

static void graph_scale_grows_to_fit_every_reading() {
    Co2History history;
    history.add(NOW - 5 * MINUTE, 350);
    history.add(NOW, 2350);
    const Co2Graph graph = history.graph(NOW, 453, 101, 1350);
    TEST_ASSERT_EQUAL(2, graph.points.size());
    TEST_ASSERT_EQUAL(100, graph.points[0].y);
    TEST_ASSERT_EQUAL(0, graph.points[1].y);
    TEST_ASSERT_EQUAL(50, graph.guideY);
}

static void graph_breaks_the_line_where_reception_stopped() {
    Co2History history;
    history.add(NOW - 60 * MINUTE, 800);
    history.add(NOW - 30 * MINUTE, 800);
    history.add(NOW + 1, 800);
    const Co2Graph graph = history.graph(NOW + 1, 453, 67, 1000);
    TEST_ASSERT_EQUAL(3, graph.points.size());
    TEST_ASSERT_FALSE(graph.points[0].connected);
    TEST_ASSERT_TRUE(graph.points[1].connected);
    TEST_ASSERT_FALSE(graph.points[2].connected);
}

// ---------- Clock changes ----------

static void same_reading_is_stored_once() {
    Co2History history;
    history.add(NOW, 800);
    history.add(NOW, 800);
    TEST_ASSERT_EQUAL(1, history.graph(NOW, 453, 67, 1000).points.size());
}

static void clock_set_back_discards_readings_from_the_future() {
    Co2History history;
    history.add(NOW - HOUR, 700);
    history.add(NOW + HOUR, 3000);
    TEST_ASSERT_EQUAL(1, history.graph(NOW, 453, 67, 1000).points.size());
    history.add(NOW, 800);
    const Co2Graph graph = history.graph(NOW + HOUR, 453, 67, 1000);
    TEST_ASSERT_EQUAL(2, graph.points.size());
    TEST_ASSERT_EQUAL(33, graph.points[1].y);
}

// ---------- Daily range ----------

static void daily_range_tracks_lowest_and_highest() {
    DailyRange range;
    float low, high;
    TEST_ASSERT_FALSE(range.get(NOW, low, high));
    range.add(NOW - 2 * HOUR, 3.1f);
    TEST_ASSERT_TRUE(range.get(NOW, low, high));
    TEST_ASSERT_EQUAL_FLOAT(3.1f, low);
    TEST_ASSERT_EQUAL_FLOAT(3.1f, high);
    range.add(NOW - HOUR, 11.8f);
    range.add(NOW, -0.5f);
    TEST_ASSERT_TRUE(range.get(NOW, low, high));
    TEST_ASSERT_EQUAL_FLOAT(-0.5f, low);
    TEST_ASSERT_EQUAL_FLOAT(11.8f, high);
}

static void daily_range_restarts_at_midnight_in_japan() {
    DailyRange range;
    float low, high;
    range.add(MIDNIGHT - 1, 20.0f);
    TEST_ASSERT_TRUE(range.get(MIDNIGHT - 1, low, high));
    TEST_ASSERT_FALSE(range.get(MIDNIGHT, low, high));
    range.add(MIDNIGHT, 5.0f);
    TEST_ASSERT_TRUE(range.get(MIDNIGHT, low, high));
    TEST_ASSERT_EQUAL_FLOAT(5.0f, low);
    TEST_ASSERT_EQUAL_FLOAT(5.0f, high);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(trend_needs_readings_from_half_an_hour_ago);
    RUN_TEST(trend_follows_a_steady_change);
    RUN_TEST(trend_ignores_small_fluctuations);
    RUN_TEST(trend_reacts_to_an_opened_window);
    RUN_TEST(trend_is_unknown_when_reception_stops);
    RUN_TEST(graph_is_empty_without_readings);
    RUN_TEST(graph_spans_six_hours);
    RUN_TEST(graph_drops_readings_older_than_six_hours);
    RUN_TEST(graph_scale_grows_to_fit_every_reading);
    RUN_TEST(graph_breaks_the_line_where_reception_stopped);
    RUN_TEST(same_reading_is_stored_once);
    RUN_TEST(clock_set_back_discards_readings_from_the_future);
    RUN_TEST(daily_range_tracks_lowest_and_highest);
    RUN_TEST(daily_range_restarts_at_midnight_in_japan);
    return UNITY_END();
}
