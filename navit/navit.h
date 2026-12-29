/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2008 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <QObject>
#include <QThreadPool>

#include "NavitInterfaces.h"
#include "graphics.h"
#include "config_loader.h"
#include "plugin_loader.h"
#include "core/alert_watcher.h"
#include "core/bookmarks_store.h"
#include "core/map_transform.h"
#include "core/open_requests.h"
#include "core/paused_trip.h"
#include "core/tunnel_drive.h"
#include "graphics_displaylist.h"

#include "coord.h"
#include "point.h"
#include "core/attribute_type.h"

class MapManager;
class VoiceManager;
class MapSwapper;
enum class MapSwapState;

class Navit : public QObject, public NavitInterface {
    Q_OBJECT
   public:
    Navit(NavitConfig &navitConfig, QObject *parent = nullptr);
    ~Navit();

    /**
     * @brief Stop drawing and handling events. The objects used by the core thread can be destroyed afterwards.
     *
     * This is done by the destructor, but has to be done earlier if something else that uses Navit is destroyed first.
     */
    void shutdown();

    // Interfaces
    void draw() override;
    bool setVehicleProfile(const QString &name) override;
    const VehicleProfile *getVehicleProfile() const override { return m_vehicleprofile; }
    const std::vector<VehicleProfile> &getVehicleProfiles() const override { return m_vehicleprofiles; }
    RouteOptions getRouteOptions() const override { return m_route_options; }
    void setAvoided(RoadKind kind, bool avoid) override;
    bool isShowingBuildings() const override {
        return m_show_buildings.load().value_or(m_performance.values().buildings);
    }
    void setShowBuildings(bool show) override;
    Performance &getPerformance() override { return m_performance; }
    void setMapDetails(Performance::Details details) override;
    AlertSettings getAlertSettings() const override;
    void setAlertSettings(const AlertSettings &settings) override;
    void chooseRoute(quint64 number) override;
    Tracking *get_tracking() override;
    void set_center(struct pcoord *center, int set_timeout_) override;
    Navigation *get_navigation() override;
    Router *get_route() override;
    SpeechService *get_speech() override;
    void zoom_level(int level, struct point *p) override;
    void set_destination(struct pcoord *c, const char *description, int async) override;
    void lookAtDestination(const RouteWaypoint &place) override;
    void lookAtRoute(const std::vector<RouteWaypoint> &stops) override;
    void startTrip() override;
    void restoreTrip() override;
    bool isTripStarted() const override { return m_trip_started; }
    int get_width() override;
    int get_height() override;
    const Transform *get_trans() const override;
    const Transform &getDrawnView() const override;
    void set_position(struct pcoord *c) override;
    void setDestinations(const std::vector<RouteWaypoint> &destinations) override;
    int get_destination_count() override;
    int get_destinations(struct pcoord *pc, int count) override;
    void add_stop(const MapCoord &place, const QString &name, std::optional<int> position) override;
    void drag_map(struct point *origin, struct point *destination) override;
    void transformView(Point2i from, Point2i to, double zoom, int rotation) override;
    void zoom_in(int factor, struct point *p) override;
    void zoom_out(int factor, struct point *p) override;
    void zoom_to_route(const QRect &viewport) override;
    void setShowOtherRoutes(bool show) override;
    void showLines(const std::vector<PointList> &lines) override;
    std::shared_ptr<const RouteResult> getShownLines() const override { return m_shown_lines; }
    QString getRecording() override;
    void set_center_cursor_draw() override;

    void setPitch(const int &pitch) override;
    void setAutozoom(const int &autozoom, const int &min, const int &max) override;
    int getPitch() const override { return m_pitch; }
    bool isFollowingVehicle() const override { return m_follow_vehicle; }
    void setFollowVehicle(bool follow) override;
    bool isTracking() const override { return m_is_tracking; }
    void setTracking(bool tracking) override;
    bool isAutozoomActive() const override { return m_autozoom_active; }
    void setAutozoomActive(bool active) override;
    int getOrientation() const override { return m_orientation; }
    void setOrientation(int orientation) override;
    int getCenterTimeout() const override { return m_config.getCenterTimeout(); }
    QString getRenderer() const override { return m_config.getRenderer(); }
    QMargins getScreenInsets() const override { return m_config.getScreenInsets(); }
    QString getOnScreenKeyboard() const override { return m_config.getOnScreenKeyboard(); }
    QString getKeyboardLayout() const override { return m_config.keyboard_layout; }
    bool isDeveloper() const override { return m_config.developer; }
    NavitSpeedWarningConfig getSpeedWarning() const override { return m_config.getSpeedWarning(); }
    NavitDrivingRestrictionsConfig getDrivingRestrictions() const override { return m_config.getDrivingRestrictions(); }
    NavitClusterConfig getCluster() const override { return m_config.getCluster(); }
    NavitKeysConfig getKeys() const override { return m_config.keys; }

    int set_layout_by_name(const QString &name) override;
    Layout *getCurrentLayout() override;
    std::vector<Layout *> getLayouts() override;
    void setLayerActive(const QString &name, bool active) override;
    MapCollection getMaps() const override { return m_plugins.getMaps(); }
    void setMapActive(Map map, bool active) override;
    MapManager *getMapManager() const override;
    VoiceManager *getVoiceManager() const override;

    bool setVehicle(const QString &name) override;
    QString getVehicleName() const override;
    QStringList getVehicleNames() const override;
    NavitVehicleState getVehicleState() const override;
    NavitSignals &getSignals() override { return m_signals; }
    BookmarksStore &getBookmarks() override { return m_bookmarks; }
    OpenRequests &getOpenRequests() override { return m_open_requests; }

    // Other public functions
    /**
     * @brief Open some maps and use them instead of the current ones, can be called from any thread
     *
     * Returns at once, another thread opens them. Maps that are used already stay open, see MapCollection::open(). The
     * ones that aren't there yet are left out if other maps are set in the meantime, or if the program ends.
     */
    void openMaps(std::vector<MapOptions> maps);
    /**
     * @brief Use other maps from now on, can be called from any thread. Does nothing after shutdown().
     *
     * Everybody gets them at once: the map, the search, the position, the route and the traffic. The route is
     * calculated again, and the last one is followed until the new one is there. Maps that are in both collections stay
     * as they are. The other ones are closed as soon as nobody is busy with them any more, usually when there is a new
     * route.
     *
     * @param maps Opening them can take long, use openMaps() for that. A thread that calls this has to be finished
     * before Navit is destroyed.
     */
    void setMaps(const MapCollection &maps);
    void draw_async(int async);
    int get_ready();
    void draw_displaylist();
    void handle_resize(int w, int h);
    void set_timeout();
    void zoom_in_cursor(int factor);
    void zoom_out_cursor(int factor);
    void remove_nth_waypoint(int n);
    void remove_waypoint();
    int check_route();
    void say(const char *text);
    void speak();
    int init();
    void set_center_cursor(int autozoom_, int keep_orientation);
    void set_center_screen(struct point *p, int set_timeout_);
    Layout *get_layout_by_name(const QString &name);
    LayoutCursor *get_layout_cursor(const QString &name);
    void layout_switch();
    int block(int block);
    int get_blocked();
    void predraw();
    void onRouteStatusChanged(RouteStatus status);
    void onRouteProgressChanged(const RouteProgress &progress);

   private:
    NavitSignals m_signals;
    OpenRequests m_open_requests;
    NavitConfig &m_config;
    /** They are not changed after Navit has started. Declared first, because the vehicle, the graphics and the display
     * list keep pointers to them and to their parts, so they have to be destroyed last. */
    std::vector<std::unique_ptr<Layout>> m_layouts;
    PluginLoader m_plugins;
    Performance m_performance;
    Graphics m_graphics;
    GraphicsDisplayList m_displaylist;
    bool m_show_other_routes = false;
    std::shared_ptr<const RouteResult> m_shown_lines; /**< See showLines() */
    /** The one that is used to display the map, one of m_layouts. The interface reads it, too. */
    std::atomic<Layout *> m_layout_current = nullptr;

    /* Only for the core thread */
    Transform m_trans;            /**< The view on the map */
    Transform m_trans_cursor;     /**< The view of the last time the map was drawn */
    std::atomic<int> m_pitch = 0; /**< The one that was set, m_trans has one that depends on the size of the map */
    BookmarksStore m_bookmarks{BookmarksStore::defaultFile()};
    double m_saved_way = 0;  /**< GivenWay::done() when the destinations were saved the last time */
    QThreadPool m_way_saver; /**< See saveGivenWay(). Has to come after the bookmarks, it waits for its thread. */
    /* only for the core thread */
    bool m_trip_started = false;               /**< See startTrip() */
    std::optional<PausedTrip> m_paused_trip;   /**< The last one that was started, if other destinations replaced it */
    std::optional<RouteWaypoint> m_new_recent; /**< Becomes a recent place when the trip to it begins */
    /** The way that the driver had chosen for his trip, until the router has found it again */
    struct ChosenWay {
        std::shared_ptr<const RouteResult> route;
        std::chrono::steady_clock::time_point end; /**< It isn't looked for any longer */
    };
    std::optional<ChosenWay> m_chosen_way;
    const std::vector<VehicleProfile> m_vehicleprofiles;
    std::atomic<const VehicleProfile *> m_vehicleprofile = nullptr; /**< One of m_vehicleprofiles */
    std::atomic<RouteOptions> m_route_options;
    std::atomic<std::optional<bool>> m_show_buildings; /**< Nothing if the user hasn't chosen it */

    std::atomic<bool> m_is_shut_down = false;
    std::shared_ptr<std::atomic<bool>> m_opening_canceled; /**< `nullptr` if no maps are being opened */
#ifdef NAVIT_USE_MAP_MANAGER
    std::unique_ptr<MapManager> m_map_manager;
    std::unique_ptr<VoiceManager> m_voice_manager; /**< Uses the SpeechService of #m_plugins */
#endif
    /** For the thread of the interface, like the one above */
    std::unique_ptr<MapSwapper> m_map_swapper;
    /** For openMaps() and for what the interface has to save, the core thread doesn't stop before it is done */
    QThreadPool m_opening;

    int m_ready = 0;
    std::atomic<bool> m_draw_requested = false; /**< Whether a call of draw_async() is already queued */
    int m_blocked = 0; /**< Whether draw operations are currently blocked. This can be a combination of the
                      following flags:
                      1: draw operations are blocked
                      2: draw operations are pending, requiring a redraw once draw operations are unblocked */
    int m_w = 0, m_h = 0;
    qint64 m_layout_switch_time = 0; /**< When layout_switch() has checked the position of the sun, in seconds */
    std::optional<bool> m_is_day;    /**< The result of it, empty until there is a position */

    /* only changed by the core thread, but the interface reads them, too */
    std::atomic<bool> m_follow_vehicle = true;
    std::atomic<bool> m_is_tracking = true;
    std::atomic<bool> m_autozoom_active = false;
    std::atomic<int> m_orientation;
    int m_autozoom_paused = 0;

    mutable std::mutex m_vehicle_state_mutex;
    NavitVehicleState m_vehicle_state;
    QString m_vehicle_name; /**< Name of the vehicle of m_plugins, can also be read if it is replaced */

    TunnelDrive m_tunnel;
    CoreTimer m_tunnel_timer{[this] { estimatePosition(); }};
    AlertWatcher m_alerts; /**< Only for the core thread */
    mutable std::mutex m_alert_settings_mutex;
    AlertSettings m_alert_settings;
    QString m_layout_before_tunnel; /**< Empty if the layout hasn't been changed because of a tunnel */

    void requestDraw();
    void updateOtherRoutes();
    void saveGivenWay();
    SavedDestination toSaved(const std::vector<RouteWaypoint> &destinations);
    void useMaps();
    void replaceMaps(const MapCollection &maps);
    void stopOpeningMaps();
    void startMapManager();
    void startVoiceManager();
    void startMapSwapper();
    /** Whether the driver needs his route now, so that the maps should stay. For any thread. */
    MapSwapState obstacleForOtherMaps();
    void updateVehiclePosition(Vehicle *vehicle, const VehicleFix &fix);
    void useVehiclePosition(
        Vehicle *vehicle, const VehicleFix &fix, std::chrono::steady_clock::time_point time,
        const EstimatedPosition *estimate = nullptr);
    void estimatePosition();
    void findWayAhead(NavitVehicleState &state);
    void updateWayAhead();
    void findAlert(NavitVehicleState &state, std::chrono::steady_clock::time_point time);
    void useAlertSettings(const AlertSettings &settings);
    void load_layouts();

    int get_cursor_pnt(struct point *p, int keep_orientation, int *dir);
    void set_cursor();
    void useVehicleProfile(const VehicleProfile &profile);
    void useRouteOptions(const RouteOptions &options);

    int restrict_to_range(int value, int min, int max);
    Point2i restrict_map_center_to_world_boundingbox(Point2i center);
    void update_transformation(Transform &tr, Point2i old, Point2i new_);

    void scale(long scale, struct point *p, int draw_);
    void autozoom(struct coord *center, int speed);
    void replaceDestination(const std::optional<RouteWaypoint> &destination, bool async);
    void pauseTrip();
    void followPausedTrip(const TrackingUpdate &position);
    void save_destinations();
    void save_destinations(const std::vector<RouteWaypoint> &destinations);
    void endTrip();
    void keepChosenWay();
    void chooseSameWay();
    void resume_navigation();
    void set_center_coord_screen(struct coord *c, struct point *p, int set_timeout_);

    void draw_vehicle(Vehicle *nv, point *pnt);
    void use_vehicle();
    void usePerformance();

    coord get_vehicle_cursor_coords(Vehicle *vehicle);
    Tracking *getActiveTracking(Vehicle *vehicle);
    bool isPositionValid(Vehicle *vehicle);
    coord_geo getPosition(Vehicle *vehicle);
    double getSpeed(Vehicle *vehicle);
    double getDirection(Vehicle *vehicle);
};
/* end of prototypes */
