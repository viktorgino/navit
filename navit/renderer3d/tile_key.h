#pragma once

#include <cmath>
#include <cstdint>
#include <functional>

#include <QPointF>
#include <QRectF>

/**
 * @brief Identifies a square part of the map with a level of detail
 *
 * The grid starts at the origin of the Mercator projection. The level of detail is the order used by the maps and
 * layouts. The four tiles with the next level of detail cover the same area as one tile.
 */
struct TileKey {
    static constexpr int pixels = 512; /**< Size of a tile on the screen if the zoom is the same as the lod */
    static constexpr int max_lod = 18;

    int lod = 0;
    int32_t x = 0;
    int32_t y = 0;

    bool operator==(const TileKey &) const = default;

    /** Mercator units per pixel this tile is made for */
    static double resolution(int lod) { return std::ldexp(1.0, 14 - lod); }
    static double size(int lod) { return pixels * resolution(lod); }
    static TileKey at(QPointF coordinate, int lod) {
        return {
            lod, static_cast<int32_t>(std::floor(coordinate.x() / size(lod))),
            static_cast<int32_t>(std::floor(coordinate.y() / size(lod)))};
    }

    double size() const { return size(lod); }
    double resolution() const { return resolution(lod); }
    /** South west corner of the tile */
    QPointF origin() const { return {x * size(), y * size()}; }
    QPointF center() const { return origin() + QPointF(size() / 2, size() / 2); }

    TileKey parent() const { return {lod - 1, x >> 1, y >> 1}; }
    TileKey child(int i) const { return {lod + 1, x * 2 + (i & 1), y * 2 + (i >> 1)}; }
    bool contains(const TileKey &other) const {
        const int shift = other.lod - lod;
        return shift >= 0 && other.x >> shift == x && other.y >> shift == y;
    }
};

template <>
struct std::hash<TileKey> {
    size_t operator()(const TileKey &key) const noexcept {
        const uint64_t v = (static_cast<uint64_t>(static_cast<uint32_t>(key.x)) << 32 | static_cast<uint32_t>(key.y));
        return std::hash<uint64_t>{}((v ^ (static_cast<uint64_t>(key.lod) << 58)) * 0x9E3779B97F4A7C15ull);
    }
};
