#include <unity.h>
#include "frame_diff.h"
#include <algorithm>
#include <cstdlib>

void setUp() {}
void tearDown() {}

static const int WIDTH = 540;
static const int HEIGHT = 960;
typedef std::vector<FrameRegion> Regions;

struct Frame {
    std::vector<uint8_t> data = std::vector<uint8_t>(WIDTH * HEIGHT / 2);
    void set(int x, int y, int color = 15) {
        uint8_t& pair = data[(y * WIDTH + x) / 2];
        pair = x % 2 ? (pair & 0xF0) | color : (pair & 0x0F) | color << 4;
    }
    void fill(int x, int y, int width, int height, int color = 15) {
        for (int row = y; row < y + height; ++row) {
            for (int column = x; column < x + width; ++column) set(column, row, color);
        }
    }
};

// A screen that already shows the blank frame.
struct Screen {
    FrameDiff diff = FrameDiff(WIDTH, HEIGHT);
    Frame frame;
    Screen() { update(); }
    Regions update() { return diff.update(frame.data.data()); }
};

static void assertRegion(int x, int y, int width, int height, bool flash, const FrameRegion& region) {
    TEST_ASSERT_EQUAL(x, region.x);
    TEST_ASSERT_EQUAL(y, region.y);
    TEST_ASSERT_EQUAL(width, region.width);
    TEST_ASSERT_EQUAL(height, region.height);
    TEST_ASSERT_EQUAL(flash, region.flash);
}

static void assertQuiet(const Regions& regions) {
    TEST_ASSERT_EQUAL(1, regions.size());
    TEST_ASSERT_FALSE(regions[0].flash);
}

static bool overlap(const FrameRegion& a, const FrameRegion& b) {
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

// ---------- Regions ----------

static void first_update_flashes_the_whole_screen() {
    FrameDiff diff(WIDTH, HEIGHT);
    const Regions regions = diff.update(Frame().data.data());
    TEST_ASSERT_EQUAL(1, regions.size());
    assertRegion(0, 0, WIDTH, HEIGHT, true, regions[0]);
}

static void unchanged_frame_needs_no_refresh() {
    Screen screen;
    TEST_ASSERT_EQUAL(0, screen.update().size());
}

static void one_pixel_refreshes_its_tile() {
    const int pixels[][4] = {{0, 0, 0, 0}, {39, 15, 20, 0}, {40, 16, 40, 16}, {539, 959, 520, 944}};
    for (const auto& p : pixels) {
        Screen screen;
        screen.frame.set(p[0], p[1], 1);
        const Regions regions = screen.update();
        TEST_ASSERT_EQUAL(1, regions.size());
        assertRegion(p[2], p[3], 20, 16, false, regions[0]);
        TEST_ASSERT_EQUAL(0, screen.update().size());
    }
}

static void erasing_is_also_a_change() {
    Screen screen;
    screen.frame.set(100, 100);
    screen.update();
    screen.frame.set(100, 100, 0);
    TEST_ASSERT_EQUAL(1, screen.update().size());
}

static void touching_tiles_become_one_region() {
    Screen screen;
    screen.frame.fill(30, 20, 100, 60);
    Regions regions = screen.update();
    TEST_ASSERT_EQUAL(1, regions.size());
    assertRegion(20, 16, 120, 64, false, regions[0]);

    // Diagonal neighbors
    screen.frame.set(300, 320);
    screen.frame.set(320, 336);
    regions = screen.update();
    TEST_ASSERT_EQUAL(1, regions.size());
    assertRegion(300, 320, 40, 32, false, regions[0]);
}

static void distant_changes_stay_separate() {
    Screen screen;
    screen.frame.set(0, 0);
    screen.frame.set(539, 959);
    TEST_ASSERT_EQUAL(2, screen.update().size());
}

static void excess_regions_are_merged_with_the_closest_one() {
    Screen screen;
    screen.frame.set(0, 0);
    screen.frame.set(0, 600);
    screen.frame.set(80, 600);
    const Regions regions = screen.update();
    TEST_ASSERT_EQUAL(2, regions.size());
    for (const FrameRegion& r : regions) {
        if (r.y == 0) assertRegion(0, 0, 20, 16, false, r);
        else assertRegion(0, 592, 100, 16, false, r);
    }
}

static void largest_region_comes_first() {
    Screen screen;
    screen.frame.set(500, 310);
    screen.frame.fill(0, 500, 500, 200);
    const Regions regions = screen.update();
    TEST_ASSERT_EQUAL(2, regions.size());
    assertRegion(0, 496, 500, 208, false, regions[0]);
    assertRegion(500, 304, 20, 16, false, regions[1]);
}

static void random_changes_are_always_covered_without_overlap() {
    srand(1);
    Screen screen;
    for (int round = 0; round < 200; ++round) {
        for (int i = rand() % 12; i >= 0; --i) {
            const int x = rand() % WIDTH, y = rand() % HEIGHT;
            screen.frame.fill(x, y, 1 + rand() % (WIDTH - x), 1 + rand() % std::min(80, HEIGHT - y), rand() % 16);
        }
        const Regions regions = screen.update();
        TEST_ASSERT_TRUE(regions.size() <= FrameDiff::MAX_REGIONS);
        for (size_t i = 0; i < regions.size(); ++i) {
            const FrameRegion& r = regions[i];
            TEST_ASSERT_TRUE(r.x >= 0 && r.y >= 0 && r.x + r.width <= WIDTH && r.y + r.height <= HEIGHT);
            TEST_ASSERT_EQUAL(0, r.x % 4 + r.y % 4 + r.width % 4 + r.height % 4);
            for (size_t j = 0; j < i; ++j) TEST_ASSERT_FALSE(overlap(r, regions[j]));
        }
        // The panel is built from the regions alone, so this fails if a change was missed.
        TEST_ASSERT_TRUE(screen.diff.panel() == screen.frame.data);
    }
}

static void pixels_are_packed_row_by_row() {
    Screen screen;
    screen.frame.set(20, 16, 1);
    screen.frame.set(39, 16, 2);
    screen.frame.set(20, 31, 3);
    const Regions regions = screen.update();
    TEST_ASSERT_EQUAL(1, regions.size());
    const std::vector<uint8_t> pixels = screen.diff.pixels(regions[0]);
    TEST_ASSERT_EQUAL(20 * 16 / 2, pixels.size());
    TEST_ASSERT_EQUAL_HEX8(0x10, pixels[0]);
    TEST_ASSERT_EQUAL_HEX8(0x02, pixels[9]);
    TEST_ASSERT_EQUAL_HEX8(0x30, pixels[150]);
}

// ---------- Flashing ----------

static void flashes_only_where_refreshes_have_piled_up() {
    Screen screen;
    for (int i = 0; i < FrameDiff::QUIET_REFRESHES; ++i) {
        screen.frame.set(100, 100, 1 + i % 2);
        assertQuiet(screen.update());
    }
    screen.frame.set(100, 100, 15);
    screen.frame.set(400, 800, 15);
    Regions regions = screen.update();
    TEST_ASSERT_EQUAL(2, regions.size());
    for (const FrameRegion& r : regions) TEST_ASSERT_EQUAL(r.y == 96, r.flash);

    screen.frame.set(100, 100, 0);
    assertQuiet(screen.update());
}

static void requested_rows_flash_once_even_if_unchanged() {
    Screen screen;
    screen.diff.flash(496, 464);
    screen.frame.set(100, 100);
    Regions regions = screen.update();
    TEST_ASSERT_EQUAL(2, regions.size());
    for (const FrameRegion& r : regions) {
        if (r.flash) assertRegion(0, 496, WIDTH, 464, true, r);
        else assertRegion(100, 96, 20, 16, false, r);
    }
    TEST_ASSERT_EQUAL(0, screen.update().size());
}

static void requested_rows_are_widened_to_whole_tiles() {
    Screen screen;
    screen.diff.flash(126, 226);
    const Regions regions = screen.update();
    TEST_ASSERT_EQUAL(1, regions.size());
    assertRegion(0, 112, WIDTH, 240, true, regions[0]);
}

static void flash_all_covers_the_whole_screen() {
    Screen screen;
    screen.diff.flashAll();
    const Regions regions = screen.update();
    TEST_ASSERT_EQUAL(1, regions.size());
    assertRegion(0, 0, WIDTH, HEIGHT, true, regions[0]);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(first_update_flashes_the_whole_screen);
    RUN_TEST(unchanged_frame_needs_no_refresh);
    RUN_TEST(one_pixel_refreshes_its_tile);
    RUN_TEST(erasing_is_also_a_change);
    RUN_TEST(touching_tiles_become_one_region);
    RUN_TEST(distant_changes_stay_separate);
    RUN_TEST(excess_regions_are_merged_with_the_closest_one);
    RUN_TEST(largest_region_comes_first);
    RUN_TEST(random_changes_are_always_covered_without_overlap);
    RUN_TEST(pixels_are_packed_row_by_row);
    RUN_TEST(flashes_only_where_refreshes_have_piled_up);
    RUN_TEST(requested_rows_flash_once_even_if_unchanged);
    RUN_TEST(requested_rows_are_widened_to_whole_tiles);
    RUN_TEST(flash_all_covers_the_whole_screen);
    return UNITY_END();
}
