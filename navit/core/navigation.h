#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>

#include <QList>
#include <QMetaType>
#include <QObject>
#include <QPointer>
#include <QString>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/router.h"
#include "navit_core_export.h"

struct NavitNavigationConfig;

/**
 * @brief Overall status of turn-by-turn navigation (matches legacy NavitRoute::Status values)
 */
enum class NavigationStatus {
    Invalid = -2,
    NoRoute = -1,
    NoDestination = 0,
    PositionWait = 1,
    Calculating = 2,
    Recalculating = 3,
    Routing = 4,
};

/**
 * @brief Turn-by-turn maneuver classification
 */
enum class ManeuverAction {
    None = 0,
    Straight,
    SlightLeft,
    Left,
    SharpLeft,
    SlightRight,
    Right,
    SharpRight,
    KeepLeft,
    KeepRight,
    ExitLeft,
    ExitRight,
    MergeLeft,
    MergeRight,
    UTurnLeft,
    UTurnRight,
    RoundaboutExit,
    Waypoint,
    Arrive,
};

/**
 * @brief Distance thresholds (in meters) at which a maneuver is announced
 */
struct AnnounceThreshold {
    int level0 = 50;  /**< Immediate ("now") announcement */
    int level1 = 200; /**< Approaching announcement */
    int level2 = 500; /**< Early preparation announcement */

    bool operator==(const AnnounceThreshold &) const = default;
};

/**
 * @brief Structured turn-by-turn maneuver for QML display and speech guidance
 */
struct Maneuver {
    ManeuverAction action = ManeuverAction::None;
    int distance = 0;              /**< Distance from current position to maneuver in meters */
    int duration = 0;              /**< Estimated travel time to maneuver in tenths of a second */
    int segmentLength = 0;         /**< Length of the road segment after this maneuver in meters */
    QString streetName;            /**< Target street name */
    QString streetNameSystematic;  /**< Target road ref/number (e.g. "B 1") */
    QString destination;           /**< Motorway/ramp signpost text */
    int exitNumber = 0;            /**< 1-based exit number for RoundaboutExit */
    bool roundaboutLeft = false;   /**< True for clockwise / left-hand traffic roundabouts */
    QString iconId;                /**< Icon stem without _bk.svg (e.g. "nav_left_2") */
    QString shortText;             /**< Concise label (e.g. "Turn left") */
    QString longText;              /**< Full UI instruction */
    QString spokenText;            /**< Localized TTS prompt */
    Point2i position{};            /**< Map coordinate of the maneuver */
    ItemType roadType = type_none; /**< Approaching road type (used for announce thresholds) */
    int announceLevel = -1;        /**< Active announcement band (-1 = none, 2 = early, 1 = near, 0 = now) */

    bool operator==(const Maneuver &) const = default;
};

/**
 * @brief C++20 turn-by-turn guidance engine replacing legacy navigation.c and announcement.c
 *
 * Follows the route of a Router and the progress on it, detects and merges maneuvers (trivial bends,
 * ramps, roundabouts with exit counts, U-turns, waypoints, arrival), manages distance-threshold
 * announcement state without duplicate spam, and emits structured maneuvers and localized speech prompts.
 */
class NAVIT_CORE_EXPORT Navigation : public QObject {
    Q_OBJECT

   public:
    explicit Navigation(QObject *parent = nullptr);
    ~Navigation() override = default;

    /** Load per-road-type announcement thresholds from navit.json config */
    void loadConfig(const NavitNavigationConfig &config);

    /** Set or override announce thresholds for a specific road item_type */
    void setAnnounceThreshold(enum item_type type, AnnounceThreshold threshold);
    AnnounceThreshold announceThreshold(enum item_type type) const;

    /** Use imperial units (feet / yards / miles) when formatting distances */
    void setImperial(bool imperial);
    bool isImperial() const { return m_imperial; }

    /** Connect to a Router to automatically update maneuvers with every new route and position */
    void setRouter(Router *router);

    /** Clear all maneuvers and reset announcement history */
    void reset();

    /** Thread-safe getters for UI / QML */
    NavigationStatus status() const;
    QList<Maneuver> maneuvers() const;
    std::optional<Maneuver> nextManeuver() const;

    /** Human-readable name for a NavigationStatus */
    static QString statusName(NavigationStatus status);
    /** Format a distance in meters as localized metric or imperial text */
    static QString formatDistance(int meters, bool imperial = false);
    /** Icon stem (without _bk.svg) for a maneuver action and roundabout parameters */
    static QString iconIdFor(ManeuverAction action, int exitNumber = 0, bool roundaboutLeft = false);

   signals:
    void statusChanged(NavigationStatus status);
    void maneuversUpdated(const QList<Maneuver> &maneuvers);
    void nextManeuverChanged(const Maneuver &maneuver);
    void announceRequested(const QString &text);

   private:
    struct AnnounceState {
        bool valid = false;
        Point2i position{};
        ManeuverAction action = ManeuverAction::None;
        int level = 99;
    };

    QPointer<Router> m_router; /**< Not owned */
    QMetaObject::Connection m_statusConn;
    QMetaObject::Connection m_routeConn;
    QMetaObject::Connection m_progressConn;

    std::shared_ptr<const RouteResult> m_route; /**< The one of the router, `nullptr` without a router */
    bool m_routeIsNew = false;                  /**< There was no progress on it yet */

    bool m_imperial = false;
    std::unordered_map<enum item_type, AnnounceThreshold> m_thresholds;
    AnnounceState m_lastAnnounced;

    mutable std::mutex m_mutex;
    NavigationStatus m_status = NavigationStatus::NoDestination;
    QList<Maneuver> m_maneuvers;

    void setStatus(NavigationStatus status);
    void showRouteStatus(RouteStatus status);
    void setRoute(const std::shared_ptr<const RouteResult> &route);
    void updateProgress(const RouteProgress &progress);
    void evaluateAnnouncement(QList<Maneuver> &maneuvers, bool isNewRoute);
    void formatTexts(Maneuver &m, int announceBand) const;
    QString actionPhrase(const Maneuver &m) const;
    QString ordinalText(int n) const;
};

Q_DECLARE_METATYPE(NavigationStatus)
Q_DECLARE_METATYPE(ManeuverAction)
Q_DECLARE_METATYPE(Maneuver)
Q_DECLARE_METATYPE(QList<Maneuver>)
