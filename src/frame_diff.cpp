#include "frame_diff.h"
#include <algorithm>
#include <cstring>

namespace {
constexpr uint8_t FLASH_REQUESTED = 255;

struct TileRect {
    int left;
    int top;
    int right;  // Exclusive, like bottom
    int bottom;
    int area() const { return (right - left) * (bottom - top); }
};

TileRect merged(const TileRect& a, const TileRect& b) {
    return {std::min(a.left, b.left), std::min(a.top, b.top),
            std::max(a.right, b.right), std::max(a.bottom, b.bottom)};
}

// Adds a rectangle, merging everything that touches or overlaps it, corners included.
void add(std::vector<TileRect>& rects, TileRect rect) {
    for (size_t i = 0; i < rects.size();) {
        const TileRect& r = rects[i];
        if (r.left > rect.right || rect.left > r.right || r.top > rect.bottom || rect.top > r.bottom) {
            ++i;
            continue;
        }
        rect = merged(rect, r);
        rects.erase(rects.begin() + i);
        i = 0;  // The larger rectangle may touch the ones already checked.
    }
    rects.push_back(rect);
}

// Merges the two rectangles whose union refreshes the fewest unchanged tiles.
void mergeClosest(std::vector<TileRect>& rects) {
    size_t first = 0, second = 1;
    int least = -1;
    for (size_t i = 0; i < rects.size(); ++i) {
        for (size_t j = i + 1; j < rects.size(); ++j) {
            const int extra = merged(rects[i], rects[j]).area() - rects[i].area() - rects[j].area();
            if (least >= 0 && extra >= least) continue;
            least = extra;
            first = i;
            second = j;
        }
    }
    const TileRect both = merged(rects[first], rects[second]);
    rects.erase(rects.begin() + second);
    rects.erase(rects.begin() + first);
    add(rects, both);
}
}  // namespace

FrameDiff::FrameDiff(int width, int height)
    : width_(width), height_(height), panel_(width * height / 2),
      age_((width / TILE_W) * (height / TILE_H), FLASH_REQUESTED) {}

void FrameDiff::flash(int top, int height) {
    const int columns = width_ / TILE_W;
    std::fill(age_.begin() + top / TILE_H * columns,
              age_.begin() + (top + height + TILE_H - 1) / TILE_H * columns, FLASH_REQUESTED);
}

std::vector<FrameRegion> FrameDiff::update(const uint8_t* frame) {
    const int columns = width_ / TILE_W;
    const int rows = height_ / TILE_H;
    const int stride = width_ / 2;
    const auto changed = [&](int column, int row) {
        if (age_[row * columns + column] == FLASH_REQUESTED) return true;
        for (int y = row * TILE_H; y < (row + 1) * TILE_H; ++y) {
            const int offset = y * stride + column * TILE_W / 2;
            if (memcmp(frame + offset, &panel_[offset], TILE_W / 2) != 0) return true;
        }
        return false;
    };

    std::vector<TileRect> rects;
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const int start = column;
            while (column < columns && changed(column, row)) ++column;
            if (column > start) add(rects, {start, row, column, row + 1});
        }
    }
    while (rects.size() > MAX_REGIONS) mergeClosest(rects);
    std::sort(rects.begin(), rects.end(), [](const TileRect& a, const TileRect& b) { return a.area() > b.area(); });

    std::vector<FrameRegion> regions;
    for (const TileRect& r : rects) {
        bool flash = false;
        for (int row = r.top; row < r.bottom; ++row) {
            for (int column = r.left; column < r.right; ++column) {
                flash = flash || age_[row * columns + column] >= QUIET_REFRESHES;
            }
        }
        for (int row = r.top; row < r.bottom; ++row) {
            for (int column = r.left; column < r.right; ++column) {
                uint8_t& age = age_[row * columns + column];
                age = flash ? 0 : age + 1;
            }
        }
        const FrameRegion region = {r.left * TILE_W, r.top * TILE_H, (r.right - r.left) * TILE_W,
                                    (r.bottom - r.top) * TILE_H, flash};
        for (int y = region.y; y < region.y + region.height; ++y) {
            const int offset = y * stride + region.x / 2;
            memcpy(&panel_[offset], frame + offset, region.width / 2);
        }
        regions.push_back(region);
    }
    return regions;
}

std::vector<uint8_t> FrameDiff::pixels(const FrameRegion& region) const {
    std::vector<uint8_t> out;
    out.reserve(region.width / 2 * region.height);
    for (int y = region.y; y < region.y + region.height; ++y) {
        const auto row = panel_.begin() + y * width_ / 2 + region.x / 2;
        out.insert(out.end(), row, row + region.width / 2);
    }
    return out;
}
