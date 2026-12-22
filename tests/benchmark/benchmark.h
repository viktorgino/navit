#pragma once

#include <functional>
#include <vector>

#include <QJsonObject>
#include <QString>

/**
 * @file
 * @brief A program that measures how long something takes, see docs/development/building.rst
 *
 * To add a case, write a function that returns it and call it in main.cpp.
 */
namespace Benchmark {

struct Case {
    /** Like "gps_fix/router/1000", from the general to the special */
    QString name;
    /**
     * @brief Prepare what is needed and measure it
     *
     * @param quick Only check that it works, the results don't have to mean anything
     * @return Usually the result of measure() and what else is of interest, empty if it has failed
     */
    std::function<QJsonObject(bool quick)> run;
};

/**
 * @brief Measure something that is done several times
 *
 * @param step Is called by this thread with the numbers from 0 to `count` - 1
 * @return The time and the memory that is allocated by this thread, both for one call. There is nothing about the
 * memory if the allocations can't be counted on this system.
 */
QJsonObject measure(int count, const std::function<void(int)> &step);

/** How much a position from GPS costs on short and long routes */
std::vector<Case> gps_fix_cases();
/** How long it takes to read the map for a route, to find the route, and to find two other ones after it */
std::vector<Case> route_cases();

}  // namespace Benchmark
