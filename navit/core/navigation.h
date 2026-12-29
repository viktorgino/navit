#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include <QList>
#include <QMetaType>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include "core/announce_times.h"
#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/lane_guidance.h"
#include "core/maneuver.h"
#include "core/prompt_builder.h"
#include "core/prompt_info.h"
#include "core/route.h"
#include "core/router.h"
#include "navit_core_export.h"

struct DriverAlert;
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
 * @brief Distance thresholds (in meters) at which a maneuver is announced, or even earlier because of AnnounceTimes
 */
struct AnnounceThreshold {
    int level0 = 50;  /**< Immediate ("now") announcement */
    int level1 = 200; /**< Approaching announcement */
    int level2 = 500; /**< Early preparation announcement */

    bool operator==(const AnnounceThreshold &) const = default;
};

/**
 * @brief A maneuver as it is shown and announced from the current position
 */
struct Maneuver : RouteManeuver {
    int distance = 0;                  /**< Distance from current position to maneuver in meters */
    int duration = 0;                  /**< Estimated travel time to maneuver in tenths of a second */
    QString iconId = {};               /**< Icon stem without _bk.svg (e.g. "nav_left_2") */
    QString shortText = {};            /**< Concise label (e.g. "Turn left") */
    QString longText = {};             /**< The whole sentence, as it is shown */
    QString spokenText = {};           /**< The same for the voice */
    AnnounceThreshold announceAt = {}; /**< The distances at which it is announced, for the next one at this speed */
    int announceLevel = -1; /**< Active announcement band of the next one (-1 = none, 2 = early, 1 = near, 0 = now) */

    bool operator==(const Maneuver &) const = default;
};

/**
 * @brief C++20 turn-by-turn guidance engine replacing legacy navigation.c and announcement.c
 *
 * Follows the route of a Router and the progress on it. The maneuvers come with the route, see find_maneuvers(). Each
 * position only changes the distances to them, and only the next ones are looked at then: how much it costs doesn't
 * depend on the length of the route. Emits the next maneuver and localized speech prompts.
 *
 * Each maneuver is announced up to three times: early (level 2), near (1) and now (0). The time that is left decides
 * when, see AnnounceTimes, but it isn't later than at the distances of AnnounceThreshold. A level is never repeated for
 * the same maneuver, whatever the speed does. One is left out if it would still be spoken when the next one is due, or
 * if it would say the same again, for example right after a vehicle has driven off.
 * If another maneuver follows immediately, the driver is told both together, and only hears "now" for the second one.
 * Otherwise the prompt that is near also tells the lanes, if they are certain and not what everybody expects. Between
 * the maneuvers of a big road, the driver is told if one of its lanes leads away.
 *
 * The route can begin some way from the vehicle, and is calculated again while it drives there. The distances aren't
 * right until it is on the route, so the driver is only told once how far away that is.
 */
class NAVIT_CORE_EXPORT Navigation : public QObject {
    Q_OBJECT

   public:
    using Time = std::chrono::milliseconds;

    /** In meters. Two maneuvers aren't told together if there is more between them. */
    static constexpr int maxCombined = 250;
    /** In meters. After a maneuver, the driver is told at once if there is nothing to do for so long. */
    static constexpr int longWay = 5000;

    explicit Navigation(QObject *parent = nullptr);
    ~Navigation() override = default;

    /** Load the times and the per-road-type announcement thresholds from navit.json config */
    void loadConfig(const NavitNavigationConfig &config);

    /** Set or override announce thresholds for a specific road item_type */
    void setAnnounceThreshold(enum item_type type, AnnounceThreshold threshold);
    AnnounceThreshold announceThreshold(enum item_type type) const;
    void setAnnounceTimes(const AnnounceTimes &times) { m_times = times; }
    const AnnounceTimes &announceTimes() const { return m_times; }

    /**
     * @brief Set how fast the vehicle is, before its position is given to the router
     *
     * Only the distances decide when a maneuver is announced as long as this isn't used.
     *
     * @param speed In km/h, 0 if the vehicle stands or if the speed isn't known
     * @param now The time of any clock that doesn't go back
     */
    void setSpeed(double speed, Time now);

    /** Of the prompts, see PromptBuilder */
    QString promptLanguage() const { return m_prompts.language(); }

    /** Use feet and miles instead of meters and kilometers */
    void setImperial(bool imperial);
    bool isImperial() const;

    /** Connect to a Router to automatically update maneuvers with every new route and position */
    void setRouter(Router *router);

    /** Clear all maneuvers and reset announcement history, until there is another route */
    void reset();

    /** Thread-safe getters for UI / QML */
    NavigationStatus status() const;
    /**
     * @brief Get the maneuvers ahead with their distances from the current position, the next one first
     *
     * The list and its texts are made with each call. Only ask for as many as are needed with each position.
     *
     * @param count Not more than this
     */
    QList<Maneuver> maneuvers(std::size_t count = std::numeric_limits<std::size_t>::max()) const;
    std::optional<Maneuver> nextManeuver() const;
    /**
     * @brief Get the maneuver after the next one, if there is so little time between them that the voice tells both
     * together
     *
     * Only for the core thread.
     */
    std::optional<Maneuver> secondManeuver() const;
    /** Why there is another route, if the driver was told about it when that came (RouteResult::closedAhead). Empty for
     * other routes, and also if he comes back to it later because he has chosen it again. */
    QString routeNotice() const;
    /**
     * @brief Get the places of the next maneuvers, for a view that comes closer there
     *
     * The ones that were just passed are also part of it, because the vehicle that is shown may not be there yet.
     * Where the driver has nothing to decide is left out: who drives onto a motorway wants to see more of it, and not
     * less.
     *
     * @param route Doesn't have to be the current one any more
     * @return In the order of the way, only a few of them
     */
    std::vector<ManeuverPlace> placesAhead(const RouteResult &route, const RouteProgress &progress) const;
    /**
     * @brief Get the lanes of the next junction, as soon as the driver has to choose one
     *
     * It doesn't have to be the one of the next maneuver, see find_route_lanes(). They come at the time of the prompt
     * that is near (level 1), and stay until the vehicle is behind the junction. There are none as long as another
     * maneuver comes first. If the driver only passes the junction, there are also none if he turns off soon after it
     * to the side where the lanes are wrong: they would contradict the instruction.
     *
     * @return Empty if there is nothing to choose now, if the lanes aren't known or if the vehicle isn't on the route
     */
    Lanes lanes() const;

    /**
     * @brief Say something that has nothing to do with the route, see DriverAlerts
     *
     * Call this after the router has the position. The prompts for the route are more important: it waits as long as
     * one of them is spoken or is due within the next seconds.
     *
     * @return Whether it is done, so that this isn't needed for the same alert again. Also if there is nothing to say,
     * or if it is too late for it. Otherwise it can be tried with the next position.
     */
    bool announceAlert(const DriverAlert &alert);

    /** Human-readable name for a NavigationStatus */
    static QString statusName(NavigationStatus status);
    /** A distance as it is shown, like "500 m" */
    static QString formatDistance(int meters, bool imperial = false) {
        return PromptBuilder::shownDistance(meters, imperial);
    }
    /** Icon stem (without _bk.svg) for a maneuver action, the others are only for a roundabout, see RouteManeuver */
    static QString iconIdFor(ManeuverAction action, int roundaboutTurn = 0, bool roundaboutLeft = false);

   signals:
    void statusChanged(NavigationStatus status);
    /** There are the maneuvers of another route, or none any more. Isn't emitted when one of them was passed. */
    void maneuversChanged();
    /** There is a new position on the route, which changes at least the distance */
    void nextManeuverChanged(const Maneuver &maneuver);
    /** The voice should say something now */
    void announceRequested(const QString &text, const PromptInfo &info);
    /**
     * @brief The voice will probably say these within the next seconds, the first one before the others
     *
     * They are guesses, because the distance in a prompt depends on the next positions. A voice that needs time to
     * make the sound can begin with it. Is emitted when they have changed, also if there are none.
     */
    void promptsExpected(const QStringList &texts);
    /**
     * @brief The vehicle has moved, this is the maneuver that comes next
     *
     * Prompts for any other PromptInfo::place are of no use any more.
     *
     * @param timeLeft Until the vehicle is there, PromptInfo::unlimited if it stands
     */
    void placeAhead(quint64 place, std::chrono::milliseconds timeLeft);
    /**
     * @brief There is another route or none any more, so that the prompts until now are wrong
     *
     * @param except Only this PromptInfo::place is still the next one, so the driver isn't told about it again. 0 if
     * there is none.
     * @param isSameTrip The other route has the same destinations, so PromptInfo::isAboutTrip still counts
     */
    void promptsOutdated(quint64 except, bool isSameTrip);

   private:
    /** A maneuver that the driver was told about. Another route may have the same one, so it isn't a pointer. */
    struct Told {
        Point2i position{};
        ManeuverAction action = ManeuverAction::None;
        int level = 0;      /**< Like Maneuver::announceLevel, 3 if it was still far away */
        int distance = 0;   /**< When it was told, in meters */
        QString text = {};  /**< What was said about it alone */
        quint64 number = 0; /**< Only for #m_ahead */

        bool isAbout(const RouteManeuver &maneuver) const {
            return position == maneuver.position && action == maneuver.action;
        }
    };

    /** Everything that the maneuvers depend on */
    struct Place {
        std::shared_ptr<const RouteResult> route; /**< `nullptr` if there are no maneuvers */
        RouteProgress progress;
        bool imperial = false;
        /** The kind of ways that are made for a slow vehicle, `type_none` for others */
        ItemType slowWays = type_none;
        std::optional<AnnounceThreshold> announceAt = {}; /**< Of the next one, if it doesn't only depend on the road */
        const RouteLanes *lanes = nullptr;                /**< What lanes() shows, a part of the route */
    };

    /** The next maneuver, and what is known about its prompts */
    struct Next {
        std::shared_ptr<const RouteResult> route;
        const RouteManeuver *maneuver = nullptr;
        const RouteManeuver *second = nullptr; /**< Has to be told together with it, `nullptr` if there is time */
        double now = 0;                        /**< How long the prompt without a distance takes, in seconds */
        double withSecond = 0;                 /**< The same together with the second one */
    };

    const PromptBuilder m_prompts;
    QPointer<Router> m_router; /**< Not owned */
    QMetaObject::Connection m_statusConn;
    QMetaObject::Connection m_routeConn;
    QMetaObject::Connection m_progressConn;

    AnnounceTimes m_times;
    Time m_now{}; /**< Of the last speed */
    std::array<double, 3> m_speeds{};
    double m_speed = 0;     /**< In m/s, see setSpeed() */
    double m_fastest = 0;   /**< The speed of the vehicle on its best roads in m/s, 0 if it isn't known */
    Time m_speakingUntil{}; /**< An estimate */
    PromptInfo m_lastInfo;  /**< Of the last prompt */

    bool m_tellAnyway = false;       /**< The next maneuver is told even if it is far away */
    bool m_wasOnRoute = false;       /**< The vehicle was on the current route */
    bool m_beginningIsKnown = false; /**< The driver knows that the route begins somewhere else */
    /** The next maneuver before there were other maps, if it is so far away that the driver wasn't told about it */
    std::optional<Told> m_expected;
    /** Where the vehicle leaves the roundabout in which it was when there were other maps, and the driver knows it */
    std::optional<Point2i> m_knownExit;
    Next m_next;
    std::optional<Told> m_told;       /**< The last one */
    std::optional<Told> m_toldSecond; /**< The one that was told together with it */
    /** The junction of the lanes that were shown last. They stay if the vehicle gets slower. */
    struct LanesAt {
        Point2i junction{};
        int distance = 0;    /**< The shortest one until now, in meters */
        bool isTold = false; /**< See announceLanes() */
        Time toldUntil{};    /**< An estimate */
    };
    std::optional<LanesAt> m_lanesAt;
    /** The next maneuver, its number is the PromptInfo::place. The same one on another route keeps it. */
    std::optional<Told> m_ahead;
    quint64 m_places = 0;          /**< How many had a number */
    QStringList m_expectedPrompts; /**< See promptsExpected() */

    mutable std::mutex m_mutex;
    NavigationStatus m_status = NavigationStatus::NoDestination;
    QString m_notice;           /**< See routeNotice() */
    uint64_t m_noticeRoute = 0; /**< The number of the last route that had one */
    std::unordered_map<enum item_type, AnnounceThreshold> m_thresholds;
    Place m_place;

    void setStatus(NavigationStatus status);
    void showRouteStatus(RouteStatus status);
    void setRoute(const std::shared_ptr<const RouteResult> &route);
    void updateProgress(const RouteProgress &progress);
    Maneuver present(const RouteManeuver &maneuver, const Place &place, bool isNext) const;
    AnnounceThreshold distancesOf(ItemType road, ItemType slowWays) const;
    Next findNext(const Place &place) const;
    int lastPromptAt(const RouteManeuver &maneuver, const AnnounceThreshold &distances) const;
    AnnounceThreshold announceAt(const Next &next, const Place &place) const;
    const RouteLanes *findLanes(const Place &place);
    void keepPrompts(const RouteResult &last, const RouteProgress &progress, const RouteResult &route);
    bool isLeavingRoundabout(const Next &next, const RouteProgress &progress) const;
    bool isTurning(const Next &next, int driven) const;
    void say(const QString &text, const PromptInfo &info = {});
    void keepPlaceAhead(const RouteResult &route, bool isElsewhere);
    void discardPrompts(bool isSameTrip);
    void tellPlaceAhead(const Maneuver &next);
    PromptInfo::Time timeTo(int distance) const;
    bool announceBeginning();
    void announce(const Maneuver &next, const Place &place, bool isEnd);
    QStringList expectedPrompts(const Maneuver &next, Place place) const;
    void expectPrompts(const QStringList &texts);
    QString withLanes(const Maneuver &next, const Place &place) const;
    void announceLanes(const Maneuver &next, const Place &place);
    double startSpeed() const;
    bool isInTime(const QString &text, int meters, double speed, double pause) const;
    bool isSoon(const Maneuver &next, int distance, bool isTimed, bool imperial) const;
};

Q_DECLARE_METATYPE(NavigationStatus)
Q_DECLARE_METATYPE(Maneuver)
Q_DECLARE_METATYPE(QList<Maneuver>)
