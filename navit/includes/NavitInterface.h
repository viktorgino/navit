#pragma once

#include <chrono>
#include <string>
#include <functional>
#include <optional>
#include <vector>

#include <QList>
#include <QMargins>
#include <QObject>
#include <QRect>
#include <QString>

#include "coord.h"
#include "core/driver_alerts.h"
#include "core/item_type.h"
#include "point.h"
#include "point2i.h"
#include "core/attribute_type.h"
#include "includes/common.h"
#include "config_loader_layout.h"
#include "NavitSignals.h"
#include "core/map_set.h"
#include "core/performance.h"
#include "core/route.h"
#include "core/route_options.h"
#include "core/vehicle_profile.h"

class Transform;
class BookmarksStore;
class MapManager;
class VoiceManager;
class Navigation;
class OpenRequests;
class Router;
class SpeechService;
class Tracking;
struct NavitClusterConfig;
struct NavitDrivingRestrictionsConfig;
struct NavitKeysConfig;
struct NavitSpeedWarningConfig;

/**
 * @brief Where the active vehicle is, matched to the street if tracking is enabled
 */
struct NavitVehicleState {
    bool valid = false;
    coord_geo position{};
    double direction = 0; /**< In degrees */
    double speed = 0;     /**< In km/h */
    /** There is no position in a tunnel, this is where the vehicle probably is. Its speed isn't known either, that is
     * only the one of the estimate. It stays like this until there is a real position, see TunnelDrive. */
    bool estimated = false;
    /** When the position was received. The vehicle has moved on since then. */
    std::chrono::steady_clock::time_point time{};
    /** The way that it will probably take, in projection_mg and without the position itself: at most 300 m of the
     * route, or of the street if it isn't on the route. Empty if nothing is known, see find_way_ahead(). */
    PointList ahead = {};
    /** Where it is on the route, nothing if it doesn't follow one */
    std::optional<RouteProgress> progress = std::nullopt;
    double lead = 0; /**< How far the position is before the one of the progress, see WayAhead::lead */
    /** What the driver has to do next on the route, empty without a progress. See Navigation::placesAhead(). */
    std::vector<ManeuverPlace> maneuvers = {};
    /** What the driver should know now, see DriverAlerts */
    std::optional<DriverAlert> alert = std::nullopt;
    int country = 0; /**< ISO 3166-1 numeric, of the street of the vehicle. 0 if it isn't known. */

    /** Nothing if it isn't known */
    std::optional<GeoCoord> knownPosition() const {
        return valid ? std::optional(GeoCoord{.lat = position.lat, .lng = position.lng}) : std::nullopt;
    }
};

class NavitInterface {
   public:
    /**
     * @brief Use another vehicle profile, also for the current route
     *
     * NavitSignals::vehicleProfileChanged() is emitted afterwards if it isn't used already.
     *
     * @return `false` if there is no such profile
     */
    virtual bool setVehicleProfile(const QString &name) = 0;
    /** @return `nullptr` if there are no profiles. Can be called from any thread. */
    virtual const VehicleProfile *getVehicleProfile() const = 0;
    /** They stay the same as long as this object exists, can be called from any thread */
    virtual const std::vector<VehicleProfile> &getVehicleProfiles() const = 0;
    /** What the driver wants of a route, in addition to the vehicle profile. Can be called from any thread. */
    virtual RouteOptions getRouteOptions() const = 0;
    /**
     * @brief Avoid a kind of streets or not, also for the current route. It is saved for the next start.
     *
     * NavitSignals::routeOptionsChanged() is emitted afterwards if it isn't like that already.
     */
    virtual void setAvoided(RoadKind kind, bool avoid) = 0;
    /** What the driver is told about on his way. Can be called from any thread. */
    virtual AlertSettings getAlertSettings() const = 0;
    /** @brief It is saved for the next start. NavitSignals::alertSettingsChanged() is emitted afterwards if it isn't
     * like that already. */
    virtual void setAlertSettings(const AlertSettings &settings) = 0;
    /**
     * @brief Use another one of Router::routes()
     *
     * NavitSignals::routeChanged() is emitted afterwards. Nothing happens if the route isn't available any more.
     *
     * @param number The RouteResult::number
     */
    virtual void chooseRoute(quint64 number) = 0;
    virtual Tracking *get_tracking() = 0;
    virtual void set_center(struct pcoord *center, int set_timeout_) = 0;
    virtual Navigation *get_navigation() = 0;
    virtual Router *get_route() = 0;
    virtual SpeechService *get_speech() = 0;
    virtual void zoom_level(int level, struct point *p) = 0;
    /** @brief Choose a destination, or end the trip if there is none. The driver only looks at the route to a new one
     * until startTrip(). */
    virtual void set_destination(struct pcoord *c, const char *description, int async) = 0;
    /** @brief The same for a place on the map that the driver may have touched by mistake: it only becomes a recent
     * place when he starts the trip. */
    virtual void lookAtDestination(const RouteWaypoint &place) = 0;
    /** @brief The same for a route with several stops, or along a RouteWaypoint::way. It replaces the destinations. */
    virtual void lookAtRoute(const std::vector<RouteWaypoint> &stops) = 0;
    /** @brief The driver goes to the current destinations. Only such a trip is there again after the next start, also
     * if he looks at the route to another destination at that moment. */
    virtual void startTrip() = 0;
    /** @brief The driver doesn't want to go to a new destination: the trip that he had started before goes on, or there
     * is no destination any more. Nothing changes if the current one was started.
     *
     * The stops that the vehicle has passed since then aren't part of it any more. Its route is there at once, also if
     * the driver had chosen another one than the usual one. Only if the vehicle has left it or if there are other maps
     * since then, a route on the same way is calculated. */
    virtual void restoreTrip() = 0;
    /** @brief Whether somebody has called startTrip() for the current destinations. Only for the core thread. */
    virtual bool isTripStarted() const = 0;
    virtual int get_width() = 0;
    virtual int get_height() = 0;
    /**
     * @brief The view that the map gets next, only for the core thread
     *
     * It can be ahead of the picture that the user sees. The user interface uses the view of that picture for a place
     * on the screen, see GraphicsFrame::view, and NavitController::mapCenter() for the place that is shown. The
     * projection is always `projection_mg`, like in the whole user interface.
     */
    virtual const Transform *get_trans() const = 0;
    /** @brief The view of the picture that is being drawn, or was drawn last. Only for the core thread. */
    virtual const Transform &getDrawnView() const = 0;
    virtual void draw() = 0;
    virtual void set_position(struct pcoord *c) = 0;
    /** @brief Replace all destinations at once, the next one is the first. They don't become recent places. A trip that
     * was started goes on with them. If there are none it doesn't end like with set_destination(): another destination
     * follows, and restoreTrip() still goes back to the trip. */
    virtual void setDestinations(const std::vector<RouteWaypoint> &destinations) = 0;
    virtual int get_destination_count() = 0;
    virtual int get_destinations(struct pcoord *pc, int count) = 0;
    /**
     * @brief Add a stop to the route, or a destination if there is none
     *
     * @param position Index of the stop among the destinations, the first one is 0. If there is none, the stop comes
     * where the detour is the shortest: on the streets of the route if it is near them, otherwise in straight lines.
     * See best_stop_position().
     */
    virtual void add_stop(const MapCoord &place, const QString &name, std::optional<int> position) = 0;
    virtual void drag_map(struct point *origin, struct point *destination) = 0;
    /**
     * @brief Move, zoom and rotate the map in one step, like with two fingers
     *
     * @param from A point on the screen
     * @param to Where the place that is shown at `from` should be afterwards
     * @param zoom More than 1 to show more details
     * @param rotation Clockwise in degrees. The direction of the vehicle isn't up any more if this isn't 0.
     */
    virtual void transformView(Point2i from, Point2i to, double zoom, int rotation) = 0;
    virtual void zoom_in(int factor, struct point *p) = 0;
    virtual void zoom_out(int factor, struct point *p) = 0;
    /**
     * @brief Show all of the route with north up, or the vehicle and the destinations as long as there is no route
     *
     * @param viewport The part of the map where it has to be, all of the map if this is empty
     */
    virtual void zoom_to_route(const QRect &viewport) = 0;
    /**
     * @brief Draw a way that isn't a route, like one in a file that the user looks at
     *
     * It is drawn instead of the other routes, and zoom_to_route() shows it.
     *
     * @param lines In projection_mg, there is none any more if it is empty
     */
    virtual void showLines(const std::vector<PointList> &lines) = 0;
    /** @brief What showLines() has set, `nullptr` if there is nothing. Only for the core thread. */
    virtual std::shared_ptr<const RouteResult> getShownLines() const = 0;
    /** @brief The file with the current drive if the user has switched that on, with everything until now. Empty if
     * there is none. Only for the core thread. */
    virtual QString getRecording() = 0;
    /** Draw the other routes that can be chosen, too. A route for another destination isn't drawn then. */
    virtual void setShowOtherRoutes(bool show) = 0;
    virtual void set_center_cursor_draw() = 0;
    virtual int set_layout_by_name(const QString &name) = 0;
    virtual void setPitch(const int &pitch) = 0;
    virtual void setAutozoom(const int &autozoom, const int &min, const int &max) = 0;
    /** The last one of setPitch(), can be called from any thread */
    virtual int getPitch() const = 0;

    /* NavitSignals tells when one of these has changed. Only the core thread changes them, any thread can read them. */
    /** Whether the map moves with the vehicle */
    virtual bool isFollowingVehicle() const = 0;
    virtual void setFollowVehicle(bool follow) = 0;
    /** Whether the position is matched to the streets */
    virtual bool isTracking() const = 0;
    virtual void setTracking(bool tracking) = 0;
    /** Whether the zoom depends on the speed */
    virtual bool isAutozoomActive() const = 0;
    virtual void setAutozoomActive(bool active) = 0;
    /** The direction that is up in degrees, -1 for the one of the vehicle */
    virtual int getOrientation() const = 0;
    virtual void setOrientation(int orientation) = 0;
    /** Whether buildings have their height on a tilted map. Can be called from any thread, like the next one. */
    virtual bool isShowingBuildings() const = 0;
    /** It is saved for the next start. NavitSignals::showBuildingsChanged() is emitted if it isn't like that already.
     */
    virtual void setShowBuildings(bool show) = 0;
    /** How much Navit does on this device. Changes of the user are only saved with setMapDetails(). */
    virtual Performance &getPerformance() = 0;
    virtual void setMapDetails(Performance::Details details) = 0;
    /** See NavitConfig::getCenterTimeout() */
    virtual int getCenterTimeout() const = 0;

    virtual QString getRenderer() const = 0;
    /** See NavitConfig::getScreenInsets() */
    virtual QMargins getScreenInsets() const = 0;
    /** See NavitConfig::getOnScreenKeyboard() */
    virtual QString getOnScreenKeyboard() const = 0;
    /** See NavitConfig::keyboard_layout */
    virtual QString getKeyboardLayout() const = 0;
    /** See NavitConfig::developer */
    virtual bool isDeveloper() const = 0;
    /** See NavitConfig::getSpeedWarning() */
    virtual NavitSpeedWarningConfig getSpeedWarning() const = 0;
    /** See NavitConfig::getDrivingRestrictions() */
    virtual NavitDrivingRestrictionsConfig getDrivingRestrictions() const = 0;
    /** See NavitConfig::getCluster() */
    virtual NavitClusterConfig getCluster() const = 0;
    /** See NavitConfig::keys */
    virtual NavitKeysConfig getKeys() const = 0;

    /**
     * @brief Use another vehicle, which is where the position comes from
     *
     * The connection of the previous one is closed. NavitSignals::vehicleChanged() is emitted afterwards.
     *
     * @param name One of getVehicleNames()
     * @return `false` if there is no such vehicle, or no plugin for it
     */
    virtual bool setVehicle(const QString &name) = 0;
    /** Get the name of the vehicle that is used, empty if there is none. Can be called from any thread. */
    virtual QString getVehicleName() const = 0;
    /** Get the vehicles that are enabled in the configuration, can be called from any thread */
    virtual QStringList getVehicleNames() const = 0;
    /** The state at the last update of the position, can be called from any thread */
    virtual NavitVehicleState getVehicleState() const = 0;
    /** Tells what has changed, as long as this object exists */
    virtual NavitSignals &getSignals() = 0;
    /** Can be used by any thread */
    virtual BookmarksStore &getBookmarks() = 0;
    /** The links and files that the user opens with Navit. Only for the thread of the user interface. */
    virtual OpenRequests &getOpenRequests() = 0;

    /** Can be called from any thread. A layout stays the same after the start, only its layers are shown or hidden. */
    virtual Layout *getCurrentLayout() = 0;
    virtual std::vector<Layout *> getLayouts() = 0;
    /** Show or hide a layer of the current layout, NavitSignals::layersChanged() is emitted afterwards */
    virtual void setLayerActive(const QString &name, bool active) = 0;
    /** The current maps, NavitSignals::mapsChanged() is emitted if there are other ones. Can be used by any thread. */
    virtual MapCollection getMaps() const = 0;
    /** Use a map or not, NavitSignals::mapsChanged() is emitted afterwards */
    virtual void setMapActive(Map map, bool active) = 0;
    /** Installs maps, only for the thread of the interface. `nullptr` if Navit was built without it, if no folder for
     * maps is set, and while the program ends. */
    virtual MapManager *getMapManager() const = 0;
    /** The same for natural voices */
    virtual VoiceManager *getVoiceManager() const = 0;
};