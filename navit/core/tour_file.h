#pragma once

#include <atomic>
#include <cstddef>
#include <vector>

#include <QByteArray>
#include <QString>

#include "core/geo_coord.h"
#include "navit_core_export.h"

class QIODevice;

/** @brief A route or a track that somebody has planned or recorded, for example a walk */
struct NAVIT_CORE_EXPORT Tour {
    enum class Kind {
        Route, /**< Its points are places to go to, nobody knows the way between them */
        Track, /**< Its points are the way */
    };
    struct Stop {
        GeoCoord position;
        QString name = {};

        bool operator==(const Stop &) const = default;
    };

    Kind kind = Kind::Track;
    QString name = {};
    std::vector<Stop> stops = {}; /**< Only of a route */
    /** Several ones if the recording was interrupted. Each has at least one point. Of a route it is the line between
     * its stops. */
    std::vector<std::vector<GeoCoord>> lines = {};

    std::size_t points() const;
    double length() const; /**< In meters, without the gaps between the lines */
    /**
     * @brief Whether the points are so close to each other that one can follow the line
     *
     * That is always the case for a track. Some programs also write all points of the way into a route.
     */
    bool hasWay() const;

    bool operator==(const Tour &) const = default;
};

/** @brief A single place in a file, like a favourite */
struct TourPlace {
    QString name;
    GeoCoord position;

    bool operator==(const TourPlace &) const = default;
};

/** @brief What is in a GPX, KML or KMZ file. The names are from somebody else, they are cleaned already. */
struct NAVIT_CORE_EXPORT TourFile {
    /** Why something is missing. There can be something nevertheless: what was before a mistake. */
    enum class Problem {
        None,
        NoFile,   /**< It isn't there, or it can't be read */
        NotKnown, /**< It is something else */
        Damaged,  /**< It ends too early, or there is a mistake in it */
        TooMuch,  /**< It is larger than TourLimits */
        Canceled,
    };

    QString name = {};
    std::vector<TourPlace> places = {};
    std::vector<Tour> tours = {};
    Problem problem = Problem::None;
    std::size_t skipped = 0; /**< Points that are nowhere on the earth */

    bool isEmpty() const { return places.empty() && tours.empty(); }
};

/** @brief Nothing in a file can be trusted, also not that it ends */
struct TourLimits {
    qint64 bytes = 64 << 20; /**< Also of what is unpacked */
    std::size_t points = 1'000'000;
    std::size_t places = 10'000;
    std::size_t tours = 1'000;
    int depth = 64; /**< Of the elements in each other */
};

/** @brief For the thread that waits for read_tour_file() */
struct TourProgress {
    std::atomic<int> percent = 0;
    std::atomic<bool> canceled = false;
};

/**
 * @brief Read a file with places, routes and tracks: GPX 1.0 and 1.1, KML or KMZ
 *
 * Can take some seconds, so it is for a thread that may wait. A file with declarations of entities is refused, and
 * nothing that a file refers to is loaded. What was read before a mistake is in the result, because a recording often
 * ends in the middle of a line when the power was switched off.
 *
 * The times of the points aren't read, nothing here needs them.
 *
 * @param progress Can be `nullptr`
 */
NAVIT_CORE_EXPORT TourFile
read_tour_file(const QString &path, TourProgress *progress = nullptr, const TourLimits &limits = {});

/** @brief The same for something that is open for reading, and isn't packed */
NAVIT_CORE_EXPORT TourFile
read_tour_file(QIODevice &file, TourProgress *progress = nullptr, const TourLimits &limits = {});

/** @brief Make a GPX file, valid for the schema of version 1.1. There are no times in it. */
NAVIT_CORE_EXPORT QByteArray write_gpx(const TourFile &file);
