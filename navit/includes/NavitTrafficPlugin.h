#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QtPlugin>

#include "core/geo_coord.h"
#include "core/item_type.h"

/** How bad the traffic is. Only used to estimate the speed if the source of an event doesn't know more about it. */
enum class TrafficSeverity {
    Unknown,
    Minor,    /**< Doesn't change the speed */
    Moderate, /**< Slow traffic, half of the usual speed */
    Major,    /**< Queuing traffic, not more than 20 km/h */
    Severe,   /**< Stationary traffic, not more than 5 km/h */
};

/** The part of the road network that is affected by an event */
struct TrafficLocation {
    enum class Direction { Forward, Backward, Both };

    /**
     * The affected road, it is matched to the streets of the map. A single point is matched to the closest street, and
     * always affects both of its directions.
     */
    std::vector<GeoCoord> line;
    std::optional<ItemRef> street;            /**< The affected street if it is known already, #line isn't used then */
    Direction direction = Direction::Forward; /**< Which traffic is affected, relative to #line or #street */

    bool operator==(const TrafficLocation &) const = default;
};

/** Something that slows down the traffic somewhere */
struct TrafficEvent {
    QString id; /**< An event replaces the previous one with the same id from the same provider */
    TrafficLocation location;
    TrafficSeverity severity = TrafficSeverity::Unknown;
    int delaySeconds = 0; /**< For passing all of the location */
    int maxspeed = 0;     /**< In km/h, 0 if it isn't known */
    bool closed = false;  /**< The road can't be used */
    QDateTime expiry;     /**< The event is removed at this time. It stays until it is cancelled if this is invalid. */
    QString description;
};

/** What has changed since the last update of a provider */
struct TrafficUpdate {
    std::vector<TrafficEvent> events; /**< New or changed events */
    QStringList cancelled;            /**< Ids of the events that are over */
};

/** @brief A source of traffic information */
class NavitTrafficProvider {
   public:
    using Deliver = std::function<void(TrafficUpdate)>;

    virtual ~NavitTrafficProvider() = default;

    /** Short identifier of the provider, for messages */
    virtual QString name() const = 0;
    /**
     * @brief Start to get traffic information
     *
     * Called from the main thread, and has to return without waiting for the information.
     *
     * @param deliver Has to be called whenever something has changed, from any thread
     * @return `false` if the provider can't be used
     */
    virtual bool start(Deliver deliver) = 0;
    /** Stop to get traffic information. `deliver` must not be called any more after this has returned. */
    virtual void stop() = 0;
};

/** Implemented by the plugins that provide traffic information, see PluginRegistry */
class NavitTrafficFactory {
   public:
    virtual ~NavitTrafficFactory() = default;
    /**
     * @param data Where to get the information from, the meaning depends on the plugin
     * @return `nullptr` on failure
     */
    virtual std::unique_ptr<NavitTrafficProvider> create(const QString &data) = 0;
};
#define NavitTrafficFactory_iid "navit.NavitTrafficFactory"
Q_DECLARE_INTERFACE(NavitTrafficFactory, NavitTrafficFactory_iid)
