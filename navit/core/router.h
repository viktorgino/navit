#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

#include <QObject>
#include <QString>
#include <QThreadPool>

#include "core/chosen_way.h"
#include "core/coordinates.h"
#include "core/geo_coord.h"
#include "core/item_type.h"
#include "core/map_set.h"
#include "core/route.h"
#include "core/route_follower.h"
#include "core/route_options.h"
#include "core/route_plan.h"
#include "core/routing_backend.h"
#include "core/vehicle_profile.h"
#include "navit_core_export.h"

struct TrackingUpdate;

/**
 * @brief The current route together with the position on it, see Router::state()
 */
struct RouteState {
    std::shared_ptr<const RouteResult> route; /**< Is never `nullptr`, but it may have no segments */
    RouteProgress progress;                   /**< Of this route */
    /** The one of the route, or `BuildingGraph` or `BuildingPath` while a new one is being calculated */
    RouteStatus status = RouteStatus::NoDestination;
    /** The current maps have no route to the destinations, so the one of the last maps is still used. The driver should
     * know that. See Router::setMaps(). It is the same if the map was only switched off, but nobody knows that before
     * another route is needed. */
    bool outdated = false;
    /** The vehicle has left the route, and there is no other one from where it is. The driver can go back, but the
     * progress and the maneuvers don't tell him anything until he is there. */
    bool lost = false;
    QString error; /**< Why there is no route, or no new one. For the user, empty if there is nothing special to tell */
};

/** A route that the driver can choose */
struct AlternativeRoute {
    std::shared_ptr<const RouteLocator> locator;
    RouteFollower follower;
};

/**
 * @brief A route that a Router had, to go back to it without a calculation. See Router::remember().
 *
 * Only the thread of the router uses it.
 */
struct RememberedRoute {
    struct Route {
        std::vector<RouteWaypoint> destinations;
        std::shared_ptr<const RouteLocator> locator;
        RouteFollower follower;
        std::vector<AlternativeRoute> others;
        bool isComplete; /**< No calculation was running for a better one or for the others */
        std::shared_ptr<const RouteResult> chosen, onChosen;
        RoutePosition position; /**< Where the vehicle was then */
        std::vector<RouteTrafficPenalty> penalties;
    };
    /** Nothing after the router has got other maps or another vehicle, so that this never keeps old maps open */
    std::optional<Route> route;
};

/**
 * @brief Has the destinations and the current route to them, and calculates another one when it is needed
 *
 * The route itself comes from a RoutingBackend. For each calculation that is the first one of setMaps() that has all
 * places of the trip and the profile of the vehicle, otherwise our own GraphRouting on the streets of the maps. A route
 * never comes from two of them. If a place is only in the region of a backend but not in the other maps, there is no
 * route: the closest street of the other maps can be 100 km away.
 *
 * They run on a dedicated background worker thread (QThreadPool max=1) with immediate atomic cancellation when
 * destinations, profile or traffic change. New positions don't cancel it: when the route is ready it is followed from
 * where the vehicle is then.
 * Synchronous computeSync() is also provided for deterministic tests.
 *
 * A route is shared by all readers and never changes. As long as the vehicle follows it, a new position only changes
 * the RouteProgress, which costs the same for short and long routes. RouteFollower decides when it has left the route.
 *
 * The last route stays until there is a new one, also if none can be found, see RouteState::lost. That is tried again
 * each time the vehicle has moved some way. If the vehicle doesn't use the new routes either, for example because the
 * driver doesn't want to turn around or because his street isn't in the map, the next ones come later and later. But as
 * long as his street is known, it is checked often whether going on has become the better way. Nobody is told about a
 * calculation that only finds the same again.
 *
 * Some streets are closed at certain hours, or only open for destinations. A route avoids them if the vehicle would
 * come at the wrong time, but a much faster one through them is one of the routes(). It comes after the other ones, and
 * is only used if the driver chooses it: see RouteResult::activeClosure(). If the hours begin before the vehicle is
 * there, or if it gets there before they end, one new route is calculated and has RouteResult::closedAhead.
 *
 * A new route is published at once. If setAlternatives() was used, other ways follow while the driver can already use
 * the first one, see routes(). They are only calculated for something that the user has asked for (another destination,
 * profile, map or option) but not each time the vehicle has left the route. An alternative disappears when the vehicle
 * has passed the place where it turns off. Without one, a vehicle that drives there gets a new route as usual.
 */
class NAVIT_CORE_EXPORT Router : public QObject {
    Q_OBJECT

   public:
    explicit Router(int destinationDistance = 50, QObject *parent = nullptr);
    ~Router() override;

    /**
     * @brief Use these maps from now on
     *
     * The current route is followed until there is one on the new maps. It also stays if there is none, or if that one
     * begins or ends somewhere else because the streets there are missing. The status is `NotFound` then, and
     * RouteState::outdated is set. The vehicle can follow it over all waypoints up to the last destination, but it is
     * lost if the vehicle leaves it or if there are other destinations.
     *
     * The other routes() are calculated again.
     *
     * @param backends Other ways to calculate routes on these maps, the preferred one first
     */
    void setMaps(MapCollection maps, std::vector<std::shared_ptr<RoutingBackend>> backends = {});
    void setProjection(projection pro);
    void setProfile(const VehicleProfile *profile);
    const VehicleProfile *profile() const { return m_profile ? &*m_profile : nullptr; }

    /** Use streets that the driver wants to avoid only if it is necessary, also for the current destinations */
    void setOptions(const RouteOptions &options, bool async = true);

    /** A map was switched on or off. A route on it stays, but if there is none it may be possible now. */
    void mapSwitched();
    const RouteOptions &options() const { return m_options; }

    /** How many other ways are calculated for a new route, 0 by default */
    void setAlternatives(int count) { m_alternatives = count; }
    int alternatives() const { return m_alternatives; }

    void setDestinationDistance(int meters) { m_destinationDistance = meters; }
    int destinationDistance() const { return m_destinationDistance; }
    projection routeProjection() const { return m_pro; }

    /** Set or replace traffic penalties (triggers async reroute if they changed and a destination is active) */
    void setTrafficPenalties(std::vector<RouteTrafficPenalty> penalties, bool async = true);
    void clearTrafficPenalties(bool async = true);

    /** Put the vehicle somewhere else. If that isn't on the route, a new one is calculated at once. */
    void setPosition(Point2i pos, projection pro, bool async = true);

    /** Set the position that the vehicle has reported, usually matched to a street by Tracking. A new route is only
     * calculated if the vehicle has certainly left the current one, see RouteFollower. */
    void setPositionFromTracking(const TrackingUpdate &update, bool async = true);

    /** The vehicle stands still and has no new position, but the time goes on: a street ahead may be closed now before
     * it gets there */
    void setStanding(bool async = true);

    /**
     * @brief Set destinations (empty clears the route)
     *
     * If the ones before the current ones are set again, for example without a new stop, their route is there at once,
     * together with the others of routes() and with what the driver had chosen. It is only calculated if the vehicle
     * has left it since then.
     *
     * If the driver has chosen a route and only some destinations are other ones, for example because of a new stop,
     * the next route stays on the chosen one. Where it leads to a stop that was removed it doesn't. If that isn't
     * possible the choice ends, and the new route is the usual one with RouteResult::hasLeftChosenWay.
     *
     * @param known A route to these destinations, from remember(). It can also begin with stops that the vehicle has
     * reached since then.
     */
    void setDestinations(
        std::vector<RouteWaypoint> waypoints, bool async = true, std::shared_ptr<RememberedRoute> known = nullptr);
    /** @return The current route, for setDestinations(). `nullptr` if there is none to the current destinations. */
    std::shared_ptr<RememberedRoute> remember();
    void setDestination(const RouteWaypoint &waypoint, bool async = true);
    void appendDestination(const RouteWaypoint &waypoint, bool async = true);
    void removeWaypoint(bool async = true);
    void removeNthWaypoint(int index, bool async = true);

    /** Cancel any in-flight background route computation */
    void cancel();

    /** Wait for any in-flight background calculation to finish (mainly for tests/shutdown) */
    void waitForIdle();

    /** Compute the current route synchronously and update result() immediately */
    void computeSync();

    /** The latest route, can be called from any thread. Is never `nullptr`, but it may have no segments. */
    std::shared_ptr<const RouteResult> result() const;

    /** The latest route and the position on it, can be called from any thread */
    RouteState state() const;

    /**
     * @brief The routes that the driver can choose from
     *
     * The usual one is the first (RouteResult::isUsual), then the one with the lowest cost. Those with streets that
     * aren't open for everybody come last.
     *
     * The current one is always part of it. It is empty while there is no route for the current destinations. Can be
     * called from any thread, see routesChanged().
     */
    std::vector<std::shared_ptr<const RouteResult>> routes() const;
    /**
     * @brief Get what is needed to calculate how a stop would change the current route, on any thread
     *
     * Whatever is calculated with it doesn't change anything here.
     *
     * @return Nothing if there is no route to the current destinations
     */
    std::optional<RoutePlan> plan() const;
    /** Whether there is a plan(), without making it */
    bool hasPlan() const;

    /**
     * @brief Use another one of routes(), without a new calculation
     *
     * If the costs change later, the new route stays on this one unless it has become much worse. This ends if all
     * destinations are other ones, or if the usual route is chosen (RouteResult::isUsual).
     *
     * @param number The RouteResult::number
     * @return `false` if it isn't available any more
     */
    bool chooseRoute(uint64_t number, bool async = true);

    /** Whether a street is part of the current route, and the vehicle hasn't left it behind */
    bool contains(const ItemRef &item) const;
    /** Whether the active route uses the street in this direction (1 or -1), see RouteLocator::leadsAlong() */
    bool leadsAlong(const ItemRef &item, int direction) const;

    /**
     * @brief Check if the vehicle reached the next waypoint or final destination
     * @return 0 = not reached, 1 = intermediate waypoint reached, 2 = final destination reached
     */
    int destinationReached() const;

    int destinationCount() const;
    std::vector<RouteWaypoint> destinations() const;
    QString destinationDescription(int index) const;
    bool hasPath() const;
    bool isRunning() const { return m_canceled != nullptr; }

   signals:
    /** The calculation of a route was started, or there is a new one. Is emitted before routeChanged(). It is also
     * `Done` without another route if the vehicle comes back to the current one during the calculation. */
    void statusChanged(RouteStatus status);
    /** There is another route, or none any more. The position on it follows with progressChanged(). */
    void routeChanged(const std::shared_ptr<const RouteResult> &route);
    /** There are other routes() than before. If the current one has changed, too, routeChanged() comes first. */
    void routesChanged();
    /** There is a new position on the current route. Isn't emitted if the route has no segments, or if the vehicle had
     * already left it when it was ready. Another one is calculated then. */
    void progressChanged(const RouteProgress &progress);

   private:
    /** Why a new route is calculated, the most important reason is the last one */
    enum class Reason {
        GoesOn,    /**< The driver doesn't turn around. Only a route that goes on in his direction is of use. */
        LeftRoute, /**< The current route would be fine if the vehicle came back */
        Costs,     /**< The current route leads to the destinations, but there may be a better one */
        Maps,      /**< The same, but it is on other maps. It is better than none if these have no route. */
        Request,   /**< The current route is for something else */
    };

    QThreadPool m_pool;
    std::shared_ptr<std::atomic<bool>> m_canceled;
    std::shared_ptr<std::atomic<bool>> m_alternativesCanceled; /**< `nullptr` if none are being calculated */

    MapCollection m_maps;
    std::vector<std::shared_ptr<RoutingBackend>> m_backends; /**< Without our own one */
    /** Of the last calculation, for the next one with these maps, destinations and profile */
    std::shared_ptr<const RoutingBackend::Kept> m_kept;
    projection m_pro = projection_mg;
    std::optional<VehicleProfile> m_profile;
    RouteOptions m_options;
    int m_destinationDistance = 50;
    int m_alternatives = 0;

    std::optional<RoutePosition> m_position; /**< The latest one of the vehicle */
    RoutePosition m_start;                   /**< Where the last calculation has started */
    RoutePosition m_routeStart;              /**< The same for the current route */
    std::optional<Reason> m_pending;         /**< There is no route for this yet */
    std::vector<RouteWaypoint> m_waypoints;
    std::vector<RouteTrafficPenalty> m_penalties;
    bool m_keptOutdated = false; /**< It mustn't be used any more, but the new calculation hasn't finished yet */
    /** For the next route. It is calculated even if the vehicle comes back to the current one then. */
    bool m_wantsAlternatives = false;
    bool m_isOnOldCosts = false;            /**< There was no route for the last change of the costs */
    int m_unused = 0;                       /**< How many new routes in a row the vehicle hasn't followed at all */
    std::vector<AlternativeRoute> m_others; /**< Without the current route */
    /** A street of the current route, the vehicle would get there while it is closed */
    struct Closing {
        ItemRef street;
        StreetClosure closure;
    };
    std::optional<Closing> m_closing; /**< Why there will be a new route, see RouteResult::closedAhead */
    uint64_t m_closingRoute = 0;      /**< The last route that was calculated again because of that */
    /** What the driver has chosen instead of the usual one */
    std::shared_ptr<const RouteResult> m_chosen;
    /** The first route on this way to the current destinations, if he has changed them since then. The next ones stay
     * on it, because it has the way to his new stops. If one of them is removed again, #m_chosen still knows the way
     * there was before. */
    std::shared_ptr<const RouteResult> m_onChosen;
    /** What the next route has to keep of the chosen one, only for new destinations */
    std::shared_ptr<const ChosenWay> m_way;
    /** The current route as long as the next one shouldn't differ without a reason, see RoutingBackend::Task::last */
    std::shared_ptr<const RouteResult> m_last;
    /** The one to the destinations before these, unless the driver has chosen another one of routes() since then */
    std::shared_ptr<RememberedRoute> m_previous;
    std::vector<std::weak_ptr<RememberedRoute>> m_remembered; /**< All that somebody still has */

    mutable std::mutex m_mutex;
    std::shared_ptr<const RouteLocator> m_locator; /**< Has the current route, is never `nullptr` */
    RouteProgress m_progress;
    RouteStatus m_status = RouteStatus::NoDestination;
    bool m_outdated = false;                                  /**< See RouteState::outdated */
    bool m_lost = false;                                      /**< See RouteState::lost */
    QString m_error;                                          /**< See RouteState::error */
    std::vector<std::shared_ptr<const RouteResult>> m_routes; /**< See routes() */

    RouteFollower m_follower; /**< Of the current route, only used by the thread of the router */

    std::atomic<uint64_t> m_lastNumber = 0; /**< The last RouteResult::number */

    void updatePosition(const RoutePosition &position, bool async);
    void setProgress(const RouteProgress &progress);
    /** Whether the next route would only be another one that isn't used */
    bool waitsForNextRoute(const RoutePosition &position, const std::optional<RoutePosition> &last);
    /** Whether going on in the same street may be better by now than the current route, which the driver doesn't use */
    bool shouldLookAhead(const RoutePosition &position) const;
    /** Calculate a new route if a street will be closed before the vehicle gets there, or if it isn't open yet then */
    void avoidClosed(bool async);
    /** The vehicle is on the current route again, so that no other one is needed */
    void returnToRoute();
    void rememberGivenWay(const RouteProgress &progress) const;
    void setStatus(RouteStatus status);
    /** @param startOver Without what the last calculation has kept */
    void triggerUpdate(Reason reason, bool startOver, bool async);
    bool wantsAlternatives() const { return m_wantsAlternatives && m_alternatives > 0; }
    /** The next route is for something else: it needn't be like the current one, and the driver can choose again */
    void forgetRoute();
    /** The current route is of no use any more, but the destinations are still the same */
    void startAgain();
    void changeDestinations(std::vector<RouteWaypoint> waypoints, bool async);
    /** @brief Go back to a route without a calculation
     * @param hasPassed The vehicle may have reached the first destinations of it
     * @return `false` if it leads somewhere else, or if the vehicle has left it */
    bool useRemembered(
        const RememberedRoute::Route &remembered, const std::vector<RouteWaypoint> &waypoints, bool hasPassed,
        bool async);
    /** What the driver has chosen, for a new route */
    const std::shared_ptr<const RouteResult> &chosenWay() const { return m_onChosen ? m_onChosen : m_chosen; }
    /** The current route for RoutingBackend::Task::last, if the driver hasn't chosen one */
    std::shared_ptr<const RouteResult> lastWay() const;
    /** @return A route to the current destinations as far as it is still useful for other ones, `nullptr` if it isn't
     */
    std::shared_ptr<const RouteResult> useful(
        const std::shared_ptr<const RouteResult> &route, const std::vector<RouteWaypoint> &next) const;
    /** Everything that a calculation needs, it doesn't depend on the router any more then */
    struct Task;
    Task makeTask(bool startOver);
    /** @return The next one is only for the case that the last one has no route. None if there can't be any. */
    std::vector<std::shared_ptr<RoutingBackend>> chooseBackends(
        const RouteRequest &request, std::span<const GeoCoord> places) const;
    struct MoreRoutes;
    struct Calculated;
    /** @brief Calculate a route on any thread. It isn't complete if it was canceled. */
    Calculated calculate(const Task &task, const std::atomic<bool> *canceled);
    void findAlternatives(MoreRoutes alternatives, bool async);
    void addAlternative(std::shared_ptr<const RouteLocator> locator);
    /** Forget the alternatives that the vehicle has left */
    void followAlternatives(const RoutePosition &position);
    /** @brief Make the list for routes() again
     * @return Whether it isn't the same as before */
    bool updateRoutes();
    /** Add the number and the maneuvers to a route and make it ready to be shared, on any thread */
    std::shared_ptr<const RouteLocator> prepare(RouteResult route);
    void applyRoute(Calculated calculated, bool async);
    /** @brief Go on with the current route because there is no other one */
    void keepRoute(Reason reason, const QString &error);
    /**
     * @brief Make a route the current one, and tell everybody
     * @return `false` if somebody has already changed it again because of that
     */
    bool useRoute(std::shared_ptr<const RouteLocator> locator, RouteFollower follower);
    void applyEmptyRoute(RouteStatus status);
    /** Destroy what was kept on the other thread, the next calculation starts over */
    void dropKept();
    /** Nobody can go back to an older route any more */
    void forgetRemembered();
    /** Whether a route is on maps that were replaced. One that is only switched off doesn't matter. */
    bool isOnOldMaps(const RouteResult &route) const;
    /** Whether the vehicle leaves the current route, and there is no more important reason for a new one */
    bool isPendingBecauseItLeft() const { return m_pending && *m_pending <= Reason::LeftRoute; }
    /** Whether a route begins or ends much farther from the places it is for than the current one */
    bool leadsElsewhere(const RouteResult &route) const;
    /** Go on with the current route behind its first waypoint. The maps may not have the rest of it any more. */
    void passWaypoint(std::vector<RouteWaypoint> next, bool async);
};
