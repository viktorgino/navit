#pragma once

#include <optional>

#include <QString>

/** @brief How high a building is, and where it begins if it is above the ground. In meters. */
struct BuildingShape {
    double bottom = 0;
    double top = 0;

    bool operator==(const BuildingShape &) const = default;

    /** What a map says about a building. Nothing has to be there, and it can be wrong. */
    struct Source {
        std::optional<int> height;
        std::optional<int> min_height;
        QString kind;                   /**< "garage", "house", "apartments", "industrial" or "church" */
        std::optional<double> ground{}; /**< The size of its ground plan in square meters */
    };

    /**
     * @brief Find the best shape for what is known
     *
     * Most buildings have no height in OpenStreetMap, and many not even a kind. Those get a usual height for their
     * size: a shed in a garden is lower than the house beside it. Heights that aren't possible are ignored.
     */
    static BuildingShape from(const Source &source);
};
