#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <QMetaType>
#include <QObject>
#include <QPointer>
#include <QString>

#include "core/coordinates.h"
#include "core/geo_coord.h"
#include "core/item_type.h"
#include "core/map_matcher.h"
#include "core/map_set.h"
#include "core/nearby_streets.h"
#include "core/only_way.h"
#include "core/vehicle_profile.h"
#include "navit_core_export.h"

class Router;
struct EstimatedPosition;
struct RegionPackage;

/**
 * @brief Raw position fix reported by a vehicle source
 */
struct VehicleFix {
    /** In km/h, a receiver doesn't know the direction of a slower vehicle */
    static constexpr double min_direction_speed = 10;

    GeoCoord coord{};
    double speed = 0.0;       /**< Speed in km/h */
    double direction = 0.0;   /**< Heading in degrees (0 = north, 90 = east) */
    bool valid = false;       /**< Whether the position is valid */
    int fixType = 2;          /**< 0 = no GPS fix (e.g., tunnel), >0 = valid fix */
    int lag = 0;              /**< Sensor lag in tenths of a second */
    qint64 timestampSecs = 0; /**< UTC epoch seconds (0 if unknown) */
    double accuracy = 0;      /**< What the receiver expects as the error of the position in meters, 0 if unknown */
    bool hasDirection = true; /**< Otherwise nobody knows #direction. The one from before the vehicle stopped counts. */

    /**
     * @brief Set #direction if the source tells it
     *
     * There often is none if the vehicle doesn't move, the last one still counts then. But a vehicle that drives can
     * have turned since then. The #speed has to be the current one.
     */
    void setDirection(std::optional<double> degrees) {
        if (degrees)
            direction = *degrees;
        else if (speed < min_direction_speed)
            return;
        hasDirection = degrees.has_value();
    }

    bool operator==(const VehicleFix &) const = default;
};

/**
 * @brief Tunable scoring and smoothing parameters for map matching
 */
struct TrackingConfig {
    static constexpr int kMaxCdfHistSize = 32;

    /** Look at the way of the vehicle up to now, see MapMatcher. Otherwise only at the last position, with the
     * preferences below. */
    bool useHistory = false;

    int anglePref = 10;
    int connectedPref = 10;
    int nostopPref = 10;
    int offroadLimitPref = 5000;
    int routePref = 300;
    int overspeedPref = 0;
    int overspeedPercentPref = 0;
    int cdfHistSize = 0; /**< Bounded heading smoothing window (0..kMaxCdfHistSize) */
};

/**
 * @brief Validity state of a map-matched tracking update
 */
enum class TrackingValidity {
    Invalid = 0, /**< Matches attr_position_valid_invalid */
    Static = 1,  /**< Matches attr_position_valid_static */
    Valid = 4,   /**< Matches attr_position_valid_valid */
};

/**
 * @brief Structured output emitted by Tracking after each fix
 */
struct TrackingUpdate {
    VehicleFix rawFix;
    TrackingValidity validity = TrackingValidity::Invalid;
    GeoCoord snappedCoord{};
    Point2i snappedMapCoord{};
    projection pro = projection_mg;
    std::optional<ItemRef> matchedItem; /**< Empty if off-road or no street matched */
    int streetFlags = 0;                /**< AF_* flags of the matched street */
    int streetDirection = 0;            /**< 1 = forward, -1 = reverse, 0 = unknown / off-road */
    int segmentIndex = 0;               /**< Segment index within the matched street polyline */
    double direction = 0.0;             /**< Vehicle / smoothed heading in degrees, see VehicleFix::hasDirection */
    double matchedDirection = 0.0;      /**< Bearing of the matched street segment in degrees */
    double speed = 0.0;                 /**< km/h (0 when static) */
    int speedLimit = -1;                /**< Road speed limit in km/h, -1 if unknown */
    QString streetName;
    QString streetNameSystematic;
    int countryId = 0;             /**< Country ID of the matched street, 0 if unknown */
    bool inTunnel = false;         /**< The street is underground (AF_UNDERGROUND) */
    bool estimated = false;        /**< There is no position, see TunnelDrive. The raw fix is an older one. */
    double offRouteDistance = 0.0; /**< Meters between raw fix and snapped point, 0 if off-road */
    /** How sure it is that the vehicle drives on the matched street, or on another one that belongs to the same way,
     * from 0 to 1. See MapMatcher::Match::confidence. Without TrackingConfig::useHistory it only is yes or no: 1 if the
     * fix is close to the street, the vehicle drives along it, and the street is the last one or connected to it. */
    double confidence = 0.0;
    /** How likely the vehicle is on the route, from 0 to 1. It is known from the last positions together, so nobody has
     * to wait for more of them. Nothing without a route, without TrackingConfig::useHistory, or at the start. */
    std::optional<double> routeProbability;
};

/**
 * @brief Signal-driven map matching service replacing legacy track.c
 *
 * Matches raw VehicleFix positions against nearby routable streets in a MapCollection using the active VehicleProfile.
 * The MapMatcher finds the street if TrackingConfig::useHistory is on. The streets and the history are stored in
 * flat arrays, so that nothing is allocated for a fix as long as the vehicle is in the same area.
 */
class NAVIT_CORE_EXPORT Tracking : public QObject {
    Q_OBJECT

   public:
    explicit Tracking(const TrackingConfig &config = {}, QObject *parent = nullptr);
    ~Tracking() override = default;

    void setConfig(const TrackingConfig &config);
    const TrackingConfig &config() const { return m_config; }

    void setMaps(MapCollection maps);
    /** @param profile Can be `nullptr`, otherwise it has to exist until another one is set or this is destroyed */
    void setProfile(const VehicleProfile *profile);
    /** @param router Streets of its route are preferred. Can be `nullptr`, and may be destroyed at any time. */
    void setRouter(const Router *router);
    void setProjection(projection pro);

    /** Discard cached candidate streets (reloaded on the next update) */
    void flush();
    /** @brief The vehicle may be somewhere else at the next position without having driven there, because the user has
     * put it there. A receiver that repeats its last position hasn't noticed that. */
    void forgetWay();
    /** @brief The next position is the first one of another receiver */
    void startAgain();

    /** Latest computed tracking state */
    const TrackingUpdate &current() const { return m_current; }

    /** Coordinates of the currently matched street in the active projection (empty if off-road) */
    std::span<const Point2i> currentStreetCoords() const;

    /** Number of candidate streets currently loaded around the vehicle */
    std::size_t candidateStreetCount() const { return m_streets.size(); }

    /**
     * @brief Get the way from the last position up to the next junction, so that the vehicle can't take another one
     *
     * This reads the streets of the map. It is only as long as necessary for a tunnel, see only_way().
     *
     * @return Empty if the vehicle isn't on a street, or if that is a part of a car park
     */
    OnlyWay onlyWay(double reach, double rest) const;
    /** @brief Use a position that TunnelDrive has estimated instead of a fix, and emit updated() */
    void useEstimate(const EstimatedPosition &estimate);

   public slots:
    /** Process a new vehicle fix, update internal state, and emit updated() */
    void update(const VehicleFix &fix);

   signals:
    void updated(const TrackingUpdate &update);

   private:
    TrackingConfig m_config;
    MapCollection m_maps;
    const VehicleProfile *m_profile = nullptr; /**< Not owned, see setProfile() */
    QPointer<const Router> m_router;           /**< Not owned */
    projection m_pro = projection_mg;

    NearbyStreets m_streets;
    MapMatcher m_matcher;
    bool m_linesLoaded = false;
    /* what the choice of the maps for the streets depended on */
    std::vector<Map> m_activeMaps;
    const RegionPackage *m_package = nullptr; /**< See packageAt(), belongs to one of the #m_activeMaps */
    std::uint64_t m_routeNumber = 0;
    Point2i m_lastUpdated{};

    // Matching state
    std::optional<std::size_t> m_currStreetIndex;
    Point2i m_currSeg[2]{};
    Point2i m_lastSeg[2]{};
    Point2i m_currIn{};
    Point2i m_currOut{};
    Point2i m_lastIn{};
    Point2i m_lastOut{};
    int m_currAngle = 0;
    bool m_hasLast = false; /**< Whether #m_lastIn is a position of the same source */
    qint64 m_lastTimeSecs = 0;
    qint64 m_matchedTimeSecs = 0; /**< Of the last fix for #m_matcher */
    bool m_noGps = false;

    // Bounded heading history ring buffer (zero heap allocations)
    std::array<double, TrackingConfig::kMaxCdfHistSize> m_dirHist{};
    int m_dirHistHead = 0;
    int m_dirHistCount = 0;

    // Cached street metadata (refreshed only when matched ItemRef changes)
    std::optional<ItemRef> m_cachedMetaItem;
    QString m_cachedStreetName;
    QString m_cachedStreetNameSystematic;
    int m_cachedSpeedLimit = -1;
    int m_cachedCountryId = 0;

    TrackingUpdate m_current;

    bool isForVehicle(const Map &map) const;
    bool isBest(const Map &map, const GeoCoord &position) const;
    const RegionPackage *packageAt(const GeoCoord &position) const;
    bool isOutdated(Point2i center) const;
    void reloadLines(Point2i center);
    std::vector<std::vector<Map>> streetSources(const GeoCoord &position) const;
    void readStreets(const std::vector<Map> &maps, Point2i center);
    void refreshStreetMetadata(const std::optional<ItemRef> &item);
    int scoreSegment(const NearbyStreets::Street &street, int segIdx, Point2i &closestOut, int bestScore) const;
    int angleDelta(int vehicleAngle, int streetAngle, int streetFlags) const;
    double smoothDirection(double rawDirection, double speed);
    /** Find the street only with this position */
    std::optional<MapMatcher::Match> matchPosition() const;
    std::optional<MapMatcher::Match> matchHistory(const VehicleFix &fix);
    std::optional<double> routeProbability() const;
    void finishUpdate();
    std::optional<OnlyWay::Street> nextStreet(const Map &map, const OnlyWay::Street &last) const;
};

Q_DECLARE_METATYPE(VehicleFix)
Q_DECLARE_METATYPE(TrackingUpdate)
