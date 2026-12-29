#pragma once

#include <stddef.h>
#include <stdint.h>
#include <vector>

// Finds which parts of the screen changed, so that only those are sent and refreshed.
// Frames are 4 bits per pixel, the left pixel in the high bits. No hardware dependency.

struct FrameRegion {
    int x;
    int y;
    int width;
    int height;
    bool flash;  // Clear ghosts by flashing instead of refreshing quietly
};

class FrameDiff {
public:
    // Regions are made of whole tiles: the display controller needs multiples of 4 pixels.
    static constexpr int TILE_W = 20;
    static constexpr int TILE_H = 16;
    // Each region waits about 0.45 s for the one before it, so merge them when there are more.
    static constexpr size_t MAX_REGIONS = 2;
    // Quiet refreshes leave ghosts. After this many in the same place, the next one flashes.
    static constexpr int QUIET_REFRESHES = 12;

    // The size must be a multiple of the tile size. The first update covers the whole screen.
    FrameDiff(int width, int height);
    // Makes the next update flash these rows, changed or not.
    void flash(int top, int height);
    void flashAll() { flash(0, height_); }
    // Returns separate regions that cover every change, largest first, and remembers the frame.
    std::vector<FrameRegion> update(const uint8_t* frame);
    // The pixels of one region, row by row
    std::vector<uint8_t> pixels(const FrameRegion& region) const;
    // What the screen shows once every returned region has been sent
    const std::vector<uint8_t>& panel() const { return panel_; }

private:
    int width_;
    int height_;
    std::vector<uint8_t> panel_;
    std::vector<uint8_t> age_;  // Quiet refreshes of each tile since it last flashed
};
