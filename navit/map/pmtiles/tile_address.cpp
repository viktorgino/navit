#include "tile_address.h"

#include <algorithm>
#include <utility>

namespace {

void rotate(std::uint32_t size, std::uint32_t &x, std::uint32_t &y, bool right, bool lower) {
    if (lower) return;
    if (right) {
        x = size - 1 - x;
        y = size - 1 - y;
    }
    std::swap(x, y);
}

}  // namespace

std::uint64_t TileAddress::firstNumber(int zoom) { return ((std::uint64_t(1) << 2 * zoom) - 1) / 3; }

std::uint64_t TileAddress::number() const {
    std::uint64_t ret = firstNumber(zoom);
    std::uint32_t px = x, py = y;
    for (std::uint32_t size = (1u << zoom) / 2; size; size /= 2) {
        const bool right = px & size, lower = py & size;
        ret += std::uint64_t(size) * size * ((right ? 3 : 0) ^ (lower ? 1 : 0));
        rotate(size, px, py, right, lower);
    }
    return ret;
}

std::optional<TileAddress> TileAddress::fromNumber(std::uint64_t number) {
    TileAddress ret;
    while (number >= firstNumber(ret.zoom + 1)) {
        if (++ret.zoom > max_zoom) return std::nullopt;
    }
    std::uint64_t rest = number - firstNumber(ret.zoom);
    for (std::uint32_t size = 1; size < 1u << ret.zoom; size *= 2) {
        const bool right = rest & 2, lower = (rest & 1) != (right ? 1u : 0u);
        rotate(size, ret.x, ret.y, right, lower);
        ret.x += right ? size : 0;
        ret.y += lower ? size : 0;
        rest /= 4;
    }
    return ret;
}

TileRange TileRange::intersected(const TileRange &other) const {
    return {std::max(x0, other.x0), std::max(y0, other.y0), std::min(x1, other.x1), std::min(y1, other.y1)};
}

std::uint64_t TileRange::skip(const TileAddress &tile) const {
    /* The tiles that have the same parent follow each other on the curve. Find the highest one that is outside. */
    int levels = 0;
    while (levels < tile.zoom) {
        const int shift = levels + 1;
        const std::int64_t x = tile.x >> shift, y = tile.y >> shift;
        const TileRange children{x << shift, y << shift, ((x + 1) << shift) - 1, ((y + 1) << shift) - 1};
        if (!intersected(children).isEmpty()) break;
        levels = shift;
    }
    const std::uint64_t first = TileAddress::firstNumber(tile.zoom);
    return first + ((((tile.number() - first) >> 2 * levels) + 1) << 2 * levels);
}
