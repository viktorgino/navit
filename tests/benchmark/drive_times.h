#pragma once

#include <QByteArray>
#include <QSize>
#include <QString>
#include <QStringList>

#include "core/geo_coord.h"

/** What this program has used of the computer so far */
struct UsedResources {
    double processor = 0; /**< Seconds, of all threads together */
    double memory = 0;    /**< Megabytes that are in the memory now, 0 if it isn't known */
    double highest = 0;   /**< The most that it ever was */

    static UsedResources now();
};

/** One drive with the whole program in a window, or full-screen where there are no windows */
struct DriveOptions {
    QString name;            /**< "parked", "jam", "town" or "motorway", for the output */
    QString preset;          /**< See "performance" in navit.json, empty for the default */
    QStringList performance; /**< Single values of that section, like "samples=2" */
    QString map;             /**< A binfile or the folder of a package, empty for the generated town */
    GeoCoord from, to;
    QSize size;
    int seconds = 20;      /**< How long it is measured */
    int faster = 1;        /**< The vehicle drives so many times faster than a real one */
    bool parked = false;   /**< There is a route, but the vehicle stands at its start */
    bool jam = false;      /**< 5 km/h, like in a traffic jam */
    bool motorway = false; /**< Begin where the route is fast, and not in the streets before it */
    bool night = false;
    bool covered = false; /**< The search is in front of the map */
    int every = 0;        /**< Print the memory again and again after so many seconds */
    QString picture;      /**< A file for a picture of the window at the end */

    /** What measure_drive() returns if this computer has nothing to measure */
    static constexpr const char *no_graphics = "The map isn't drawn by the graphics hardware";

    /** Print the names of the columns of measure_drive() */
    static void printHead();
};

/**
 * @brief Drive and print a line with the pictures per second, the time of the processor and the memory
 *
 * There can only be one drive in a process, because the memory of the last one would count as well.
 *
 * @return Why it isn't possible, empty if it is
 */
QString measure_drive(const DriveOptions &options);
