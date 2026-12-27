#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <vector>

#include <QString>
#include <QStringList>
#include <QtPlugin>

#include "core/geo_coord.h"
#include "core/map_driver.h"
#include "core/lane_guidance.h"
#include "core/route_options.h"
#include "core/signpost.h"

/** What is known about a file with routing data, from the manifest of its package */
struct RoutingDataOptions {
    QString path;
    std::optional<quint64> dataset; /**< Number of the build that the file has to be from, not checked if it's empty */
    /** What can be calculated, with the names of the manifest like "car" or "pedestrian". The file itself doesn't tell
     * it: without the paths there would still be a route for bicycles, but it would only use roads for cars. */
    QStringList profiles{QStringLiteral("car")};
};

/** What is in a file with routing data */
struct RoutingDataInfo {
    QString version;     /**< Of the program that made it, like "3.9.3" */
    quint64 dataset = 0; /**< The same number in all files that were made together */
    int tiles = 0;
};

/** A street of NavitRoutingData::streets(), and where the vehicle drives on it */
struct DirectedStreet {
    ItemId street;
    int direction = 1; /**< 1 like the street, -1 against it */

    bool operator==(const DirectedStreet &) const = default;
};

/** The clock beside the streets. All times are in seconds since 1970. */
struct RoutingClock {
    struct Offset {
        qint64 from;    /**< UTC */
        qint64 seconds; /**< Added to UTC since then */
    };
    qint64 departure = 0; /**< UTC */
    /** The first one is before the departure. If nobody knows the time they are empty, and streets that are closed at
     * certain hours count as closed then. */
    std::vector<Offset> offsets = {};
};

struct RoutingQuery {
    struct Start {
        DirectedStreet street;
        double cost = 0; /**< How many seconds longer another way can take before this one is used */
    };

    /** Makes streets more expensive, so that the route keeps away from known ones or stays on them */
    struct ExtraCosts {
        struct Street {
            DirectedStreet street; /**< Both directions of it are meant */
            int percent = 0;       /**< How much more it costs */
        };
        std::vector<Street> streets = {};
        int others = 0;     /**< How much more all other streets cost in percent */
        double leaving = 0; /**< To change between one of the streets and the others, in seconds */
    };

    std::vector<GeoCoord> places; /**< The start, the places on the way and the destination */
    QString profile = QStringLiteral("car");
    /** The streets where the vehicle is. The start is on the one with the best route. If they are empty or have no
     * route, it is on the street that is the closest one to the first place. */
    std::vector<Start> starts = {};
    /** Where the vehicle drives to in degrees, only for the closest street. The other ones are used if there is no
     * route. */
    std::optional<int> heading = std::nullopt;
    /** Only wishes, see RouteOptions::costFactor(). The data has no RoadKind::Seasonal. */
    RoadKinds avoid = {};
    ExtraCosts extra = {}; /**< To find another route than the best one */
    RoutingClock clock = {};
    /** Also use streets that are only for destinations when the vehicle gets there, but for everybody at other hours.
     * Streets that are closed or never open for everybody aren't meant. */
    bool through = false;
    std::vector<ItemId> accepted = {}; /**< The same, but only these streets */
    bool shortest = false;             /**< Instead of the fastest route, only for vehicles with an engine */
    int top_speed = 0; /**< The vehicle never drives faster, in km/h. 0 is the usual one of the profile. */
    double height = 0; /**< Of the vehicle in meters, like the others. 0 is the usual one of the profile. */
    double width = 0;
    double length = 0;
    double weight = 0;      /**< In tons */
    double axle_weight = 0; /**< In tons */
};

/** The hours in which a street is closed, or only for destinations. UTC in seconds since 1970. */
struct StreetHours {
    bool active = true;             /**< When the vehicle gets there. If not, these are the next hours. */
    std::optional<qint64> from, to; /**< Nothing if it is more than a day away, or if nobody knows the time */
    /** It is open when the vehicle gets there, but not before this time. Nothing if it is open since the departure. */
    std::optional<qint64> opened = std::nullopt;
};

/** A street of a route, or a part of it */
struct RoutedStreet {
    DirectedStreet street;
    double begin = 0, end = 1; /**< The part that is used, from 0 to 1 in the direction of the route */
    int leg = 0;               /**< The first one leads to the second one of RoutingQuery::places */
    double duration = 0;       /**< In seconds */
    double waiting = 0;        /**< How much time the junction at its end takes in addition, in seconds */
    /** What the search has compared, also in seconds: with what the driver wants to avoid, but without
     * RoutingQuery::extra. The junction before the street is part of it, not the one at its end: routes that separate
     * at a junction have come to it at the same cost. */
    double cost = 0;
    QString destination; /**< What is on the signs, several places have a ';' between them */
    /** Not for streets that are only used because the start, a stop or the destination is there */
    std::optional<StreetHours> hours = std::nullopt;
    /** Everything that is on the signs where the street begins, without the country and the classes of the roads.
     * Several streets in a row can have the same one. */
    Signpost sign = {};
    /** From left to right, only if they belong to the junction at its end and if there are at least two */
    std::vector<LaneArrows> lanes = {};
};

struct RoutingAnswer {
    enum class Status {
        Done,
        Canceled,
        Failed, /**< See #error */
    };

    Status status = Status::Failed;
    QString error;       /**< Why there is no route, for the user */
    double length = 0;   /**< In meters */
    double duration = 0; /**< In seconds */
    /** In the order of the way. Each leg has at least one, and begins where the last one ends. */
    std::vector<RoutedStreet> streets;
    /** There may be a better route with RoutingQuery::through, the search came to a street where that matters */
    bool leftOut = false;
};

/** @brief An open file with routing data. Can be used by several threads at the same time. */
class NavitRoutingData {
   public:
    virtual ~NavitRoutingData() = default;
    /**
     * @brief The streets of the data as a map, for MapUse::Streets
     *
     * They are the ones that the routes are made of. Exists as long as this, `nullptr` if the plugin doesn't have it.
     */
    virtual const MapDriver *streets() const { return nullptr; }

    /**
     * @brief The streets that begin where another one ends, also if no vehicle may drive there
     *
     * The same street into the other direction is one of them. Empty if there is no such street.
     */
    virtual std::vector<DirectedStreet> streetsAfter(const DirectedStreet &street) const = 0;

    virtual RoutingDataInfo info() const = 0;
    /**
     * @brief Calculate a route, this can take some seconds
     *
     * @param canceled Set it from another thread to stop the calculation
     */
    virtual RoutingAnswer calculate(const RoutingQuery &query, const std::atomic<bool> *canceled = nullptr) = 0;
};

/** Implemented by the plugins that calculate routes on their own data, see PluginRegistry */
class NavitRoutingFactory {
   public:
    virtual ~NavitRoutingFactory() = default;
    /**
     * @brief Open and check a file with routing data
     *
     * This reads a bit of each part of the file, so not in the thread of the GUI. The file must not be changed as long
     * as it is open, and it can't be deleted on Windows. The libraries of plugins are never unloaded, so the data can
     * exist longer than the factory.
     *
     * @param error Why the file can't be used, for the user
     * @return `nullptr` on failure
     */
    virtual std::unique_ptr<NavitRoutingData> open(const RoutingDataOptions &options, QString *error) = 0;
};
#define NavitRoutingFactory_iid "navit.NavitRoutingFactory/6"
Q_DECLARE_INTERFACE(NavitRoutingFactory, NavitRoutingFactory_iid)
