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

struct RoutingQuery {
    std::vector<GeoCoord> places; /**< The start, the places on the way and the destination */
    QString profile = QStringLiteral("car");
};

struct RoutingAnswer {
    enum class Status {
        Done,
        Canceled,
        Failed, /**< See #error */
    };

    Status status = Status::Failed;
    QString error;              /**< Why there is no route, for the user */
    double length = 0;          /**< In meters */
    double duration = 0;        /**< In seconds */
    std::vector<GeoCoord> line; /**< Begins and ends on the streets, not exactly at the places */
    QStringList streets;        /**< The names of the streets in their order, without the ones that have no name */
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
#define NavitRoutingFactory_iid "navit.NavitRoutingFactory/1"
Q_DECLARE_INTERFACE(NavitRoutingFactory, NavitRoutingFactory_iid)
