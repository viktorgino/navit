#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include <QMetaType>
#include <QObject>
#include <QString>

#include "core/coordinates.h"
#include "core/geo_coord.h"
#include "core/item_type.h"
#include "core/map_set.h"
#include "core/vehicle_profile.h"
#include "navit_core_export.h"

struct route;
struct street_data;

/**
 * @brief Raw position fix reported by a vehicle source
 */
struct VehicleFix {
    GeoCoord coord{};
    double speed = 0.0;       /**< Speed in km/h */
    double direction = 0.0;   /**< Heading in degrees (0 = north, 90 = east) */
    bool valid = false;       /**< Whether the position is valid */
    int fixType = 2;          /**< 0 = no GPS fix (e.g., tunnel), >0 = valid fix */
    int lag = 0;              /**< Sensor lag in tenths of a second */
    qint64 timestampSecs = 0; /**< UTC epoch seconds (0 if unknown) */

    bool operator==(const VehicleFix &) const = default;
};

/**
 * @brief Tunable scoring and smoothing parameters for map matching
 */
struct TrackingConfig {
    static constexpr int kMaxCdfHistSize = 32;

    int anglePref = 10;
    int connectedPref = 10;
    int nostopPref = 10;
    int offroadLimitPref = 5000;
    int routePref = 300;
    int overspeedPref = 0;
    int overspeedPercentPref = 0;
    int tunnelExtrapolation = 0; /**< Tenths of a second; 0 disables extrapolation */
    int cdfHistSize = 0;         /**< Bounded heading smoothing window (0..kMaxCdfHistSize) */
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
    double direction = 0.0;             /**< Vehicle / smoothed heading in degrees */
    double matchedDirection = 0.0;      /**< Bearing of the matched street segment in degrees */
    double speed = 0.0;                 /**< km/h (0 when static) */
    int speedLimit = -1;                /**< Road speed limit in km/h, -1 if unknown */
    QString streetName;
    QString streetNameSystematic;
    int countryId = 0;             /**< Country ID of the matched street, 0 if unknown */
    bool inTunnel = false;         /**< True when underground (AF_UNDERGROUND) or extrapolating in a tunnel */
    double offRouteDistance = 0.0; /**< Meters between raw fix and snapped point (or nearest road if off-road) */
};

/**
 * @brief Signal-driven map matching service replacing legacy track.c
 *
 * Matches raw VehicleFix positions against nearby routable streets in a MapSet using the active VehicleProfile.
 * Candidate street geometry and history buffers are stored in flat, bounded arrays so per-fix updates perform zero
 * heap allocations once the local street cache is warm.
 */
class NAVIT_CORE_EXPORT Tracking : public QObject {
    Q_OBJECT

   public:
    explicit Tracking(const TrackingConfig &config = {}, QObject *parent = nullptr);
    ~Tracking() override = default;

    void setConfig(const TrackingConfig &config);
    const TrackingConfig &config() const { return m_config; }

    void setMapSet(MapSet mapset);
    void setProfile(const VehicleProfile *profile);
    void setRoute(struct route *route);
    void setProjection(projection pro);

    /** Discard cached candidate streets (reloaded on the next update) */
    void flush();

    /** Latest computed tracking state */
    const TrackingUpdate &current() const { return m_current; }

    /** Coordinates of the currently matched street in the active projection (empty if off-road) */
    std::span<const Point2i> currentStreetCoords() const;

    /**
     * @brief Populate a C street_data struct for the currently matched street (for legacy route.c until Chunk 6.3)
     *
     * The returned pointer is owned by Tracking and valid until the next update() or flush().
     * @return nullptr if no street is currently matched
     */
    const struct street_data *currentStreetData() const;

    /** Number of candidate streets currently loaded around the vehicle */
    std::size_t candidateStreetCount() const { return m_streets.size(); }

   public slots:
    /** Process a new vehicle fix, update internal state, and emit updated() */
    void update(const VehicleFix &fix);

   signals:
    void updated(const TrackingUpdate &update);

   private:
    struct CandidateStreet {
        ItemRef ref;
        int flags = 0;
        int maxspeed = -1;
        std::size_t coordOffset = 0;
        std::size_t coordCount = 0;
        std::size_t angleOffset = 0;
    };

    TrackingConfig m_config;
    MapSet m_mapset;
    const VehicleProfile *m_profile = nullptr;
    struct route *m_route = nullptr;
    projection m_pro = projection_mg;

    // Flat candidate-street cache (reused across reloads to avoid heap churn)
    std::vector<CandidateStreet> m_streets;
    std::vector<Point2i> m_coordPool;
    std::vector<int> m_anglePool;
    bool m_linesLoaded = false;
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
    qint64 m_lastTimeSecs = 0;
    bool m_noGps = false;
    bool m_extrapolatingTunnel = false;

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

    // Reusable buffer for currentStreetData() C interop
    mutable std::vector<std::byte> m_streetDataBuf;

    TrackingUpdate m_current;

    void reloadLines(Point2i center);
    void refreshStreetMetadata(const std::optional<ItemRef> &item);
    int scoreSegment(const CandidateStreet &street, int segIdx, Point2i &closestOut, int bestScore) const;
    int angleDelta(int vehicleAngle, int streetAngle, int streetFlags) const;
    double smoothDirection(double rawDirection, double speed);
};

Q_DECLARE_METATYPE(VehicleFix)
Q_DECLARE_METATYPE(TrackingUpdate)
