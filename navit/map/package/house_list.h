#pragma once

#include <optional>
#include <span>
#include <vector>

#include <QString>

#include "core/place_index.h"

/** @brief The house numbers of a street as they are in the search index of a map package */
struct HouseList {
    static constexpr int max_houses = 50000;

    qint64 street = 0; /**< Only copied to PlaceIndex::House::street */
    /* the position of the street in millionths of a degree, the first house is relative to it */
    qint64 lat = 0;
    qint64 lng = 0;
    QString postcodes; /**< The ones of its houses, with `|` between them */
    std::span<const unsigned char> data;

    /**
     * @brief Get the houses, sorted by their numbers
     *
     * Each house depends on all the ones before it.
     *
     * @return Nothing if anything is wrong with the list, or if it has more than #max_houses
     */
    std::optional<std::vector<PlaceIndex::House>> read() const;
};
