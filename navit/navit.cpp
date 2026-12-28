/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2009 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#define _USE_MATH_DEFINES 1
#include "config.h"
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include "navit.h"
#include "core/bookmarks_import.h"
#include "core/cached_file.h"
#include "core/core_thread.h"
#include "core/logging.h"
#ifdef NAVIT_USE_MAP_MANAGER
#include "core/map_manager.h"
#endif
#include "core/given_way.h"
#include "core/map_set.h"
#include "core/map_swapper.h"
#include "core/only_way.h"
#include "core/package_routing.h"
#include "core/plugin_registry.h"
#include "core/stop_position.h"
#include "core/sun.h"
#include "core/voice_manager.h"
#include "core/way_ahead.h"
#include "runtime_paths.h"

#include "core/attribute_type.h"
#include "core/item_type.h"
#include "coord.h"
#include "point.h"
#include "projection.h"

/**
 * @defgroup navit The navit core instance
 * @brief navit is the object containing most global data structures.
 *
 * Among others:
 * - a set of maps
 * - one or more vehicles
 * - a graphics object for rendering the map
 * - a gui object for displaying the user interface
 * - a route object
 * - a navigation object
 * @{
 */

static NavitGraphicsFactory &graphics_factory() {
    auto *factory = PluginRegistry::instance().find<NavitGraphicsFactory>("qt");
    if (!factory) qFatal("The plugin graphics_qt can't be loaded. Is it part of \"plugins\" in navit.json?");
    return *factory;
}

static Transform initial_transform(const NavitConfig &config) {
    const std::optional<Point2i> center = from_geo(projection_mg, {config.center.lat, config.center.lng});
    return Transform(
        {center.value_or(Point2i{}), projection_mg}, 256, config.orientation != -1 ? config.orientation : 0);
}

static std::vector<VehicleProfile> load_vehicle_profiles() {
    const QString path = NavitPaths::resolveConfigFile(QStringLiteral("navit_vehicleprofiles.json"));
    NavitVehicleProfilesConfig config;
    QString error;
    if (!ConfigLoader::loadVehicleProfiles(path, config, &error)) {
        qCWarning(lcCore) << "Routes can't be calculated, failed to load the vehicle profiles" << path << ":" << error;
        return {};
    }
    return VehicleProfile::fromConfig(config);
}

Navit::Navit(NavitConfig &navitConfig, QObject *parent)
    : QObject(parent),
      m_config(navitConfig),
      m_plugins(m_config, *this, this),
      m_performance(m_config.performance),
      m_graphics(*this, graphics_factory(), this),
      m_displaylist(m_graphics),
      m_trans(initial_transform(navitConfig)),
      m_trans_cursor(m_trans),
      m_vehicleprofiles(load_vehicle_profiles()),
      m_orientation(navitConfig.orientation) {
    m_opening.setMaxThreadCount(1);
    m_performance.setDetails(Performance::fromString(m_bookmarks.mapDetails()));
    usePerformance();
    connect(&m_performance, &Performance::changed, this, &Navit::usePerformance);
    m_plugins.loadModules();

    m_autozoom_paused = 0;
    m_layout_before_tunnel = "";

    m_bookmarks.setRecentsLimit(m_config.recentdest_count);
    if (m_bookmarks.isNew()) import_old_bookmarks(m_bookmarks, qEnvironmentVariable("NAVIT_USER_DATADIR"));

    useRouteOptions(m_bookmarks.routeOptions().value_or(m_config.route.getOptions()));

    useAlertSettings(m_bookmarks.alertSettings().value_or(m_config.alerts.settings));

    if (SpeechService *speech = m_plugins.getSpeech()) {
        speech->setMuted(m_bookmarks.isVoiceMuted());
        /* The user interface doesn't wait for the disk. There is one thread, so the last change is the last one that is
         * saved. */
        connect(speech, &SpeechService::mutedChanged, this, [this](bool muted) {
            m_opening.start([this, muted] { m_bookmarks.setVoiceMuted(muted); });
        });
    }

    m_show_buildings = m_bookmarks.showBuildings();

    m_layout_switch_time = 0;

    load_layouts();

    /* both are emitted from the core thread */
    connect(&m_graphics, &Graphics::resized, this, &Navit::handle_resize, Qt::DirectConnection);
    connect(&m_graphics, &Graphics::predraw, this, &Navit::predraw, Qt::DirectConnection);
    qCDebug(lcCore, "return %p", this);

    init();

    CoreThread::start();
    if (Vehicle *vehicle = m_plugins.getVehicle()) CoreThread::adopt(vehicle);
    if (Router *router = m_plugins.getRoute()) CoreThread::adopt(router);
    if (Navigation *nav = m_plugins.getNavigation()) CoreThread::adopt(nav);
#ifdef NAVIT_ENABLE_TRAFFIC
    if (TrafficService *traffic = m_plugins.getTraffic()) CoreThread::adopt(traffic);
#endif
    startMapManager();
    startMapSwapper();
    startVoiceManager();
}

void Navit::startMapManager() {
    const NavitMapManagerConfig &config = m_config.map_manager;
    if (config.folder.isEmpty()) return;
#ifdef NAVIT_USE_MAP_MANAGER
    const auto expand = [](const QString &path) { return QDir::cleanPath(NavitPaths::expand(path).value(0)); };
    const QString folder = expand(MapSettings::chosenFolder(config.folder));
    MapManagerOptions options;
    if (!config.catalog.isEmpty()) {
        options.catalog = QUrl(config.catalog, QUrl::StrictMode);
        if (options.catalog.scheme() != QLatin1String("https") || options.catalog.host().isEmpty()) {
            qCWarning(lcConfig) << "The catalog of the maps needs an address with https, not" << config.catalog;
            options.catalog.clear();
        }
    }
    options.catalog_file = QFileInfo(BookmarksStore::defaultFile()).dir().filePath("catalog.json");
    options.settings_file = MapSettings::defaultFile();
    if (MapSettings::canChoose(config.folder)) options.inner_folder = expand(config.folder);
    options.check_updates = config.check_updates;
    options.wifi_only = config.wifi_only;
    options.network = std::make_shared<SystemNetwork>();
    options.drives = find_drives;
    /* Anywhere else it could be a card that isn't there now. A new folder would be on the wrong disk then. */
    const bool is_chosen = !options.inner_folder.isEmpty() && folder != options.inner_folder;
    options.store.may_create_folder = !is_chosen && folder.startsWith(QDir::homePath() + u'/');
    m_map_manager = std::make_unique<MapManager>(folder, std::move(options));
#else
    if (!config.catalog.isEmpty())
        qCWarning(lcConfig) << "Maps can't be loaded, Navit was built without NAVIT_ENABLE_DOWNLOADS or libzstd";
#endif
}

MapManager *Navit::getMapManager() const {
#ifdef NAVIT_USE_MAP_MANAGER
    return m_map_manager.get();
#else
    return nullptr;
#endif
}

void Navit::startVoiceManager() {
    const NavitVoicesConfig &config = m_config.speech.voices;
    SpeechService *const speech = m_plugins.getSpeech();
    if (config.folder.isEmpty() || !speech) return;
#ifdef NAVIT_USE_MAP_MANAGER
    const auto expand = [](const QString &path) {
        return path.isEmpty() ? path : QDir::cleanPath(NavitPaths::expand(path).value(0));
    };
    const QString folder = expand(config.folder);
    VoiceManagerOptions options;
    if (!config.catalog.isEmpty()) {
        options.catalog = QUrl(config.catalog, QUrl::StrictMode);
        if (options.catalog.scheme() != QLatin1String("https") || options.catalog.host().isEmpty()) {
            qCWarning(lcConfig) << "The catalog of the voices needs an address with https, not" << config.catalog;
            options.catalog.clear();
        }
    }
    options.settings_file = VoiceSettings::defaultFile();
    options.catalog_file = QFileInfo(options.settings_file).dir().filePath("voices.json");
    options.store.may_create_folder = folder.startsWith(QDir::homePath() + u'/');
    options.engine.program = expand(config.engine.program);
    for (const QString &argument : config.engine.arguments)
        options.engine.arguments
            << (argument.startsWith(u'~') || argument.contains(u'$') ? expand(argument) : argument);
    options.engine_folder = QFileInfo(folder).dir().filePath("voice-engine");
    options.network = std::make_shared<SystemNetwork>();
    options.drives = find_drives;
    if (!qEnvironmentVariableIsSet("NAVIT_DRIVES"))
        options.folders << QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (const Navigation *navigation = m_plugins.getNavigation()) options.language = navigation->promptLanguage();
    options.output = expand(m_config.speech.process.output);
    options.rate = m_config.speech.rate;
    options.volume = m_config.speech.volume;
    options.is_enabled = m_config.speech.enabled;
    m_voice_manager = std::make_unique<VoiceManager>(*speech, folder, std::move(options));
    m_voice_manager->setNeedsWifi(m_config.map_manager.wifi_only);
    if (MapManager *const maps = m_map_manager.get()) {
        /* there is one setting for all downloads */
        const auto update = [this, maps] { m_voice_manager->setNeedsWifi(maps->needsWifi()); };
        connect(maps, &MapManager::settingsChanged, m_voice_manager.get(), update);
        update();
    }
#endif
}

VoiceManager *Navit::getVoiceManager() const {
#ifdef NAVIT_USE_MAP_MANAGER
    return m_voice_manager.get();
#else
    return nullptr;
#endif
}

void Navit::startMapSwapper() {
    MapSwapper::Program program;
    program.maps = [this] { return getMaps(); };
    program.use = [this](const MapCollection &maps, std::function<void()> done) {
        CoreThread::run([this, maps, done = std::move(done)] {
            if (m_is_shut_down) return;
            stopOpeningMaps();
            replaceMaps(maps);
            done();
        });
    };
    program.obstacle = [this] { return obstacleForOtherMaps(); };
    m_map_swapper = std::make_unique<MapSwapper>(m_plugins.mapSources(), std::move(program));
    connect(&m_signals, &NavitSignals::mapsChanged, m_map_swapper.get(), &MapSwapper::mapsChanged);
    /* the signals of the program come from the core thread */
    connect(m_map_swapper.get(), &MapSwapper::noticed, this, [this](const QString &text) {
        CoreThread::run([this, text] { emit m_signals.noticed(text); });
    });
#ifdef NAVIT_USE_MAP_MANAGER
    MapManager *const manager = m_map_manager.get();
    if (!manager) return;
    MapSwapper *const swapper = m_map_swapper.get();
    connect(manager, &MapManager::folderChanged, swapper, &MapSwapper::setFolder);
    connect(manager, &MapManager::othersInstalled, swapper, &MapSwapper::request);
    connect(swapper, &MapSwapper::packagesChanged, manager, &MapManager::setMapsInUse);
    connect(swapper, &MapSwapper::storageChanged, manager, &MapManager::storageChanged);
    connect(swapper, &MapSwapper::stateChanged, manager, [manager, swapper] { manager->setSwap(swapper->state()); });
    manager->setMapsInUse(swapper->packagesInUse());
#endif
}

MapSwapState Navit::obstacleForOtherMaps() {
    const Router *router = m_plugins.getRoute();
    if (!router) return MapSwapState::Done;
    const RouteStatus status = router->state().status;
    if (status == RouteStatus::BuildingGraph || status == RouteStatus::BuildingPath) return MapSwapState::Calculation;
    /* A vehicle that stands has time. For the others the new route has to be there before the next prompt is due. */
    constexpr double min_speed = 5, min_distance = 300, min_seconds = 20;
    const Navigation *navigation = m_plugins.getNavigation();
    const double speed = getVehicleState().speed;
    if (!navigation || speed < min_speed) return MapSwapState::Done;
    const std::optional<Maneuver> next = navigation->nextManeuver();
    const bool is_soon = next && next->distance < std::max(min_distance, speed / 3.6 * min_seconds);
    return is_soon ? MapSwapState::Maneuver : MapSwapState::Done;
}

Tracking *Navit::get_tracking() { return m_plugins.getTracking(); }

void Navit::draw_async(int async) {
    CoreThread::run([this, async] {
        if (m_blocked) {
            m_blocked |= 2;
            return;
        }
        m_displaylist.load_mapset(m_plugins.getMaps(), m_trans, m_layout_current, async, 1);
    });
}

/**
 * @brief Draw the map as soon as the core thread has handled everything that is already queued
 *
 * Requests that are made before that happens are combined.
 */
void Navit::requestDraw() {
    if (m_draw_requested.exchange(true)) return;
    CoreThread::post([this] {
        m_draw_requested = false;
        if (m_ready == 3) draw_async(0);
    });
}

void Navit::draw() { requestDraw(); }

int Navit::get_ready() { return m_ready; }

void Navit::draw_displaylist() {
    CoreThread::run([this] {
        if (m_ready == 3) m_displaylist.draw(m_trans, m_layout_current, 1);
    });
}

void Navit::onRouteStatusChanged(RouteStatus status) {
    if (status == RouteStatus::Done || status == RouteStatus::NoDestination || status == RouteStatus::NotFound) {
        updateWayAhead();
        emit m_signals.routeChanged();
    }
    if (m_ready != 3) return;
    if (status != RouteStatus::Done) return;
    if (m_plugins.getVehicle()) {
        if (m_plugins.getVehicle()->getFollowCursor() == 1) return;
        if (m_plugins.getVehicle()->getFollowCursor() <= m_plugins.getVehicle()->getFollow())
            m_plugins.getVehicle()->setFollowCursor(m_plugins.getVehicle()->getFollow());
    }
    requestDraw();
}

void Navit::onRouteProgressChanged(const RouteProgress &progress) {
    m_displaylist.set_route_progress(progress);
    saveGivenWay();
    emit m_signals.routeProgressChanged();
}

void Navit::handle_resize(int w, int h) {
    m_ready |= 2;
    int firstcall = 0;

    /* Fix for #1135: Check if pitch was set while w and h were 0. In this case set pitch
     * again so transformation value is set correctly */
    if (m_w == 0 && m_h == 0) {
        firstcall = 1;
    }

    m_w = w;
    m_h = h;

    /* Fix for #1135: Now w and h are set initially, we can set pitch value again
     *
     */
    if (firstcall) {
        setPitch(m_config.pitch);
    }

    m_trans.setScreenSize(w, h);
    m_graphics.init();
    struct point_rect rect = {{0, 0}, {w, h}};
    m_graphics.set_rect(&rect);
    if (m_ready == 3) {
        /* About to resize. Cancel drawing whatever it is */
        m_displaylist.draw_cancel();
        /* draw again even if we did not cancel anything */
        draw_async(1);
    }
}

int Navit::get_width() { return m_w; }

int Navit::get_height() { return m_h; }

int Navit::restrict_to_range(int value, int min, int max) {
    if (value > max) {
        value = max;
    }
    if (value < min) {
        value = min;
    }
    return value;
}

/** The largest distance from the center of the world to the edge of a map, in projection_mg */
static constexpr int world_half_size = 20000000;

Point2i Navit::restrict_map_center_to_world_boundingbox(Point2i center) {
    return {
        restrict_to_range(center.x, -world_half_size, world_half_size),
        restrict_to_range(center.y, -world_half_size, world_half_size)};
}

/**
 * @brief Change map center position by translating from "old" to "new".
 */
void Navit::update_transformation(Transform &tr, Point2i old, Point2i new_) {
    /* Code for rotation was removed in rev. 5252; see Trac #1078. */
    const std::optional<Point2i> coord_old = tr.toMap(old), coord_new = tr.toMap(new_);
    if (!coord_old || !coord_new) return;
    const Point2i center = tr.center();
    tr.setCenter(restrict_map_center_to_world_boundingbox(
        {center.x + coord_old->x - coord_new->x, center.y + coord_old->y - coord_new->y}));
}

/** The map goes back with the next position if the vehicle is followed. The user interface knows when this has to be.
 */
void Navit::set_timeout() {
    if (Vehicle *vehicle = m_plugins.getVehicle()) vehicle->setFollowCursor(1);
}

void Navit::scale(long scale, struct point *p, int draw_) {
    if (scale < m_config.zoom_min) scale = m_config.zoom_min;
    if (scale > m_config.zoom_max) scale = m_config.zoom_max;
    const std::optional<Point2i> before = p ? m_trans.toMap(to_point2i(*p)) : std::nullopt;
    m_trans.setScale(scale);
    if (before) {
        if (const std::optional<Point2i> after = m_trans.toMap(to_point2i(*p))) {
            const Point2i center = m_trans.center();
            m_trans.setCenter({center.x + before->x - after->x, center.y + before->y - after->y});
        }
    }
    if (draw_) requestDraw();
}

/**
 * @brief Automatically adjusts zoom level
 *
 * This function automatically adjusts the current
 * zoom level according to the current speed.
 *
 * @param this_ The navit struct
 * @param center The "immovable" point - i.e. the vehicles position if we're centering on the vehicle
 * @param speed The vehicles speed in meters per second
 * @param dir The direction into which the vehicle moves
 */
void Navit::autozoom(struct coord *c, int speed) {
    struct point pc;
    int distance;
    double new_scale;
    long scale_;

    if (!m_autozoom_active) {
        return;
    }

    if (m_autozoom_paused) {
        m_autozoom_paused--;
        return;
    }

    distance = speed * m_config.autozoom_secs;

    const int w = m_trans.width(), h = m_trans.height();
    const std::optional<Point2i> center = m_trans.toScreen(m_trans.pro(), to_point2i(*c));
    if (!center) return;
    pc = to_point(*center);

    scale_ = m_trans.scale();

    /* We make sure that the point we want to see is within a certain range
     * around the vehicle. The radius of this circle is the size of the
     * screen. This doesn't necessarily mean the point is visible because of
     * perspective etc. Quite rough, but should be enough. */

    if (w > h) {
        new_scale = static_cast<double>(distance) / h * 16;
    }
    else {
        new_scale = static_cast<double>(distance) / w * 16;
    }

    if (abs(static_cast<int>(new_scale) - static_cast<int>(scale_)) < 2) {
        return;  // Smoothing
    }
    if (new_scale > m_config.autozoom_max) new_scale = m_config.autozoom_max;
    if (new_scale < m_config.autozoom_min) new_scale = m_config.autozoom_min;
    if (new_scale != scale_) scale(static_cast<long>(new_scale), &pc, 0);
}

/**
 * Change the current zoom level, zooming closer to the ground
 *
 * @param navit The navit instance
 * @param level The zoom level between 0-18
 * @param p The invariant point (if set to nullptr, default to center)
 * @returns nothing
 */

void Navit::zoom_level(int level, struct point *p) {
    CoreThread::run([this, level, fixed = p ? std::make_optional(*p) : std::nullopt]() mutable {
        if (level > 18) {
            level = 18;
        }
        if (level < 0) {
            level = 0;
        }

        long scale_ = 2 << level;

        if (m_autozoom_active) {
            m_autozoom_paused = 10;
        }
        scale(scale_, fixed ? &*fixed : nullptr, 1);
    });
}

/**
 * Change the current zoom level, zooming closer to the ground
 *
 * @param navit The navit instance
 * @param factor The zoom factor, usually 2
 * @param p The invariant point (if set to nullptr, default to center)
 * @returns nothing
 */
void Navit::zoom_in(int factor, struct point *p) {
    long scale_ = m_trans.scale() / factor;
    if (m_autozoom_active) {
        m_autozoom_paused = 10;
    }
    if (scale_ < 1) scale_ = 1;
    scale(scale_, p, 1);
}

/**
 * Change the current zoom level, further to the ground
 *
 * @param navit The navit instance
 * @param factor The zoom factor, usually 2
 * @param p The invariant point (if set to nullptr, default to center)
 * @returns nothing
 */
void Navit::zoom_out(int factor, struct point *p) {
    long scale_ = m_trans.scale() * factor;
    if (m_autozoom_active) {
        m_autozoom_paused = 10;
    }
    scale(scale_, p, 1);
}

void Navit::zoom_in_cursor(int factor) {
    struct point p;
    if (m_plugins.getVehicle() && m_plugins.getVehicle()->getFollowCursor() <= 1 && get_cursor_pnt(&p, 0, nullptr)) {
        zoom_in(factor, &p);
        m_plugins.getVehicle()->setFollowCursor(m_plugins.getVehicle()->getFollow());
    }
    else
        zoom_in(factor, nullptr);
}

void Navit::zoom_out_cursor(int factor) {
    struct point p;
    if (m_plugins.getVehicle() && m_plugins.getVehicle()->getFollowCursor() <= 1 && get_cursor_pnt(&p, 0, nullptr)) {
        zoom_out(2, &p);
        m_plugins.getVehicle()->setFollowCursor(m_plugins.getVehicle()->getFollow());
    }
    else
        zoom_out(2, nullptr);
}

void Navit::setPitch(const int &pitch) {
    if (m_config.pitch != pitch) {
        m_config.pitch = pitch;
        m_pitch = pitch;
        m_trans.setPitch(
            round(m_config.pitch * sqrt(240 * 320) / sqrt(m_w * m_h)));  // Pitch corrected for window resolution
        requestDraw();
    }
}
void Navit::setAutozoom(const int &autozoom, const int &min, const int &max) {
    m_config.autozoom_secs = autozoom;
    m_config.autozoom_min = min;
    m_config.autozoom_max = max;
}
void Navit::predraw() {
    /* m_trans can have changed while the map was loaded for this picture */
    m_trans_cursor = m_displaylist.view();
    if (Vehicle *vehicle = m_plugins.getVehicle()) draw_vehicle(vehicle, nullptr);
}

/**
 * Start or add a given set of coordinates for route computing. It isn't a trip before startTrip().
 *
 * @param navit The navit instance
 * @param c The coordinate to start routing to
 * @param description A label which allows the user to later identify this destination in the former destinations
 * selection
 * @param async Set to 1 to do route calculation asynchronously
 * @return nothing
 */
void Navit::set_destination(struct pcoord *c, const char *description, int async) {
    std::optional<RouteWaypoint> destination;
    if (c) destination = {{c->x, c->y}, c->pro, QString::fromUtf8(description)};
    CoreThread::run([this, destination, async] {
        if (destination)
            m_bookmarks.addRecent({destination->description, to_geo(destination->pro, destination->point)});
        replaceDestination(destination, async != 0);
    });
}

void Navit::lookAtDestination(const RouteWaypoint &place) {
    CoreThread::run([this, place] {
        replaceDestination(place, true);
        m_new_recent = place;
    });
}

void Navit::lookAtRoute(const std::vector<RouteWaypoint> &stops) {
    CoreThread::run([this, stops] {
        Router *router = m_plugins.getRoute();
        if (!router || stops.empty()) return;
        m_new_recent.reset();
        pauseTrip();
        m_chosen_way.reset();
        router->setDestinations(stops);
        emit m_signals.destinationChanged();
        if (m_ready == 3) requestDraw();
    });
}

/** @param destination Nothing to end the trip */
void Navit::replaceDestination(const std::optional<RouteWaypoint> &destination, bool async) {
    m_new_recent.reset();
    if (Router *router = m_plugins.getRoute()) {
        if (!destination) {
            router->setDestinations({}, async);
            endTrip();
        }
        else if (m_config.waypoints_flag == 0 || router->destinationCount() == 0) {
            pauseTrip();
            router->setDestination(*destination, async);
        }
        else {
            router->appendDestination(*destination, async);
        }
    }
    m_chosen_way.reset();
    save_destinations();

    emit m_signals.destinationChanged();

    if (m_plugins.getRoute() && m_ready == 3 && !(m_config.flags & 4)) requestDraw();
}

void Navit::add_stop(const MapCoord &place, const QString &name, std::optional<int> position) {
    CoreThread::run([=, this] {
        Router *router = m_plugins.getRoute();
        if (!router) return;
        std::vector<RouteWaypoint> stops = router->destinations();
        std::optional<int> index = position;
        if (const auto plan = index ? std::nullopt : router->plan()) index = best_stop_position(*plan, place);
        if (!index) index = best_stop_position(getVehicleState().knownPosition(), stops, place);
        stops.insert(
            stops.begin() + std::clamp(*index, 0, static_cast<int>(stops.size())), {place.point, place.pro, name});
        m_bookmarks.addRecent({name, to_geo(place.pro, place.point)});
        setDestinations(stops);
    });
}

void Navit::setDestinations(const std::vector<RouteWaypoint> &destinations) {
    CoreThread::run([this, destinations] {
        Router *router = m_plugins.getRoute();
        if (!router) return;
        if (destinations.empty()) pauseTrip();
        m_chosen_way.reset();
        router->setDestinations(destinations);
        save_destinations();

        emit m_signals.destinationChanged();
        if (m_ready == 3) requestDraw();
    });
}

void Navit::startTrip() {
    CoreThread::run([this] {
        const Router *router = m_plugins.getRoute();
        if (!router || router->destinationCount() == 0 || m_trip_started) return;
        const std::vector<RouteWaypoint> destinations = router->destinations();
        m_trip_started = true;
        m_paused_trip.reset();
        /* he may have gone back to another one since then */
        if (const auto recent = std::exchange(m_new_recent, std::nullopt);
            recent && std::ranges::count(destinations, *recent))
            m_bookmarks.addRecent({recent->description, to_geo(recent->pro, recent->point)});
        save_destinations();
        emit m_signals.destinationChanged();
    });
}

void Navit::restoreTrip() {
    CoreThread::run([this] {
        Router *router = m_plugins.getRoute();
        if (!router || m_trip_started) return;
        const std::optional<PausedTrip> trip = std::exchange(m_paused_trip, std::nullopt);
        m_new_recent.reset();
        m_trip_started = trip && !trip->destinations().empty();
        router->setDestinations(
            m_trip_started ? trip->destinations() : std::vector<RouteWaypoint>(), true,
            m_trip_started ? trip->rememberedRoute() : nullptr);
        /* If the maps were replaced since then, the router only knows the usual route after that. The other ones
         * follow, the calculation takes some seconds on a slow board. */
        constexpr std::chrono::minutes max_time(1);
        const std::shared_ptr<const RouteResult> chosen = m_trip_started ? trip->chosenRoute() : nullptr;
        m_chosen_way.reset();
        if (chosen && chosen->options == router->options())
            m_chosen_way = {.route = chosen, .end = std::chrono::steady_clock::now() + max_time};
        emit m_signals.destinationChanged();
        if (m_ready == 3) requestDraw();
    });
}

/** Has to be called before other destinations replace the ones of the trip */
void Navit::pauseTrip() {
    if (!std::exchange(m_trip_started, false)) return;
    Router *router = m_plugins.getRoute();
    const bool is_looking = m_chosen_way && std::chrono::steady_clock::now() <= m_chosen_way->end;
    m_paused_trip.emplace(
        router->destinations(), router->state(), router->destinationDistance(),
        is_looking ? m_chosen_way->route : nullptr, router->remember());
}

/** The driver looks at the route to another place, but he still drives */
void Navit::followPausedTrip(const TrackingUpdate &position) {
    if (!m_paused_trip || !m_paused_trip->update(position)) return;
    /* it would lead him back to a stop where he has already been, also after the next start */
    if (m_paused_trip->destinations().empty())
        endTrip();
    else
        save_destinations(m_paused_trip->destinations());
}

void Navit::endTrip() {
    m_trip_started = false;
    m_paused_trip.reset();
    m_way_saver.waitForDone();
    m_bookmarks.setDestination(std::nullopt);
}

/** The streets of other maps have other numbers, so the router only knows the usual route then */
void Navit::keepChosenWay() {
    constexpr std::chrono::minutes max_time(1);
    const auto end = std::chrono::steady_clock::now() + max_time;
    const Router *router = m_plugins.getRoute();
    const std::shared_ptr<const RouteResult> route = router ? router->result() : nullptr;
    if (m_chosen_way && m_chosen_way->end >= std::chrono::steady_clock::now())
        m_chosen_way->end = end;
    else if (route && !route->segments.empty() && !route->isUsual)
        m_chosen_way = {.route = without_maps(*route), .end = end};
}

/** Use the way that the driver had chosen before, if it is one of the routes. They come one after the other. */
void Navit::chooseSameWay() {
    Router *router = m_plugins.getRoute();
    if (!router || !m_chosen_way) return;
    if (std::chrono::steady_clock::now() > m_chosen_way->end) {
        m_chosen_way.reset();
        return;
    }
    if (const auto number = find_same_way(router->routes(), router->result()->number, *m_chosen_way->route))
        router->chooseRoute(*number);
}

/**
 * @brief Retrieves destinations from the route
 *
 * Prior to calling this method, you may want to retrieve the number of destinations by calling
 * {@link navit_get_destination_count(NavitHandle)} and assigning a buffer of sufficient capacity.
 *
 * If the return value equals `count`, the buffer was either just large enough or too small to hold the
 * entire list of destinations; there is no way to tell from the result which is the case.
 *
 * If the Navit instance does not have a route, the result is 0.
 *
 * @param this_ The Navit instance
 * @param pc Pointer to an array of projected coordinates which will receive the destination coordinates
 * @param count Capacity of `pc`
 * @return The number of destinations stored in `pc`, never greater than `count`
 */
int Navit::get_destinations(struct pcoord *pc, int count) {
    Router *router = m_plugins.getRoute();
    if (!router || !pc || count <= 0) return 0;
    const std::vector<RouteWaypoint> wps = router->destinations();
    const int n = std::min(count, static_cast<int>(wps.size()));
    for (int i = 0; i < n; ++i) pc[i] = {wps[i].pro, wps[i].point.x, wps[i].point.y};
    return n;
}

/**
 * @brief Get the destinations count for the route
 *
 * @param this The Navit instance
 * @return destination count for the route, or 0 if the Navit instance has no route
 */
int Navit::get_destination_count() {
    if (!m_plugins.getRoute()) return 0;
    return m_plugins.getRoute()->destinationCount();
}

void Navit::remove_nth_waypoint(int n) {
    CoreThread::run([this, n]() mutable {
        if (!m_plugins.getRoute()) return;
        if (m_plugins.getRoute()->destinationCount() > 1) {
            m_plugins.getRoute()->removeNthWaypoint(n);
            save_destinations();
            emit m_signals.destinationChanged();
        }
        else {
            set_destination(nullptr, nullptr, 0);
        }
    });
}

void Navit::remove_waypoint() {
    CoreThread::run([this]() mutable {
        if (!m_plugins.getRoute()) return;
        if (m_plugins.getRoute()->destinationCount() > 1) {
            m_plugins.getRoute()->removeWaypoint();
            save_destinations();
            emit m_signals.destinationChanged();
        }
        else {
            set_destination(nullptr, nullptr, 0);
        }
    });
}

/**
 * @brief Checks if a route is calculated
 *
 * This function checks if a route is calculated.
 *
 * @param this_ The navit struct whose route should be checked.
 * @return True if the route is set, false otherwise.
 */
int Navit::check_route() {
    if (m_plugins.getRoute()) {
        return m_plugins.getRoute()->hasPath() ? 1 : 0;
    }

    return 0;
}

/** Remember where the trip goes to, for resuming the navigation. As long as the driver only looks at the route to
 * another destination the last trip stays in the file, so it is also there after the power was turned off. */
void Navit::save_destinations() {
    const Router *router = m_plugins.getRoute();
    if (router && m_trip_started) save_destinations(router->destinations());
}

void Navit::save_destinations(const std::vector<RouteWaypoint> &destinations) {
    m_way_saver.waitForDone();
    m_bookmarks.setDestination(toSaved(destinations));
}

SavedDestination Navit::toSaved(const std::vector<RouteWaypoint> &destinations) {
    SavedDestination saved;
    m_saved_way = 0;
    for (const RouteWaypoint &stop : destinations) {
        if (stop.way) {
            SavedWay way{.waypoint = static_cast<int>(saved.waypoints.size()), .line = {}, .done = stop.way->done()};
            for (const Point2i &point : stop.way->line()) way.line << to_geo(projection_mg, point);
            if (saved.waypoints.isEmpty()) m_saved_way = way.done;
            saved.ways << way;
        }
        saved.waypoints << SavedPlace{stop.description, to_geo(stop.pro, stop.point)};
    }
    return saved;
}

/** After a power failure the vehicle goes on where it was, and not at the start of the way. It needn't be exact, see
 * GivenWay::whereToJoin(). */
void Navit::saveGivenWay() {
    constexpr double distance = 3000; /* each time wears out the flash memory */
    if (!m_trip_started) return;
    const std::vector<RouteWaypoint> destinations = m_plugins.getRoute()->destinations();
    if (destinations.empty() || !destinations.front().way) return;
    const double done = destinations.front().way->done();
    if (done <= 0 || (m_saved_way > 0 && done <= m_saved_way + distance)) return;
    /* the vehicle drives, so nobody waits for the disk here. All others wait until this is done, the last one counts.
     */
    m_way_saver.start([this, saved = toSaved(destinations)] { m_bookmarks.setDestination(saved); });
}

/** Go on with the navigation if it was active when the program or the power was turned off */
void Navit::resume_navigation() {
    if (!m_plugins.getRoute() || !m_plugins.getVehicle()) return;
    const std::optional<SavedDestination> saved = m_bookmarks.destination();
    if (!saved) return;
    std::vector<RouteWaypoint> wps;
    for (const SavedPlace &waypoint : saved->waypoints) {
        if (const std::optional<Point2i> c = from_geo(m_trans.pro(), waypoint.geo))
            wps.push_back({*c, m_trans.pro(), waypoint.label});
    }
    if (wps.empty()) return;
    /* if a place was left out, nobody knows any more where the ways belong to */
    if (static_cast<qsizetype>(wps.size()) == saved->waypoints.size()) {
        for (const SavedWay &way : saved->ways) {
            if (way.waypoint >= saved->waypoints.size()) continue;
            wps[way.waypoint].way = GivenWay::of({{way.line.cbegin(), way.line.cend()}});
            if (wps[way.waypoint].way) wps[way.waypoint].way->setDone(way.done);
        }
    }
    qCInfo(lcCore) << "Resuming the navigation to" << wps.back().description;
    m_trip_started = true;
    m_plugins.getRoute()->setDestinations(std::move(wps), true);
}

void Navit::say(const char *text) {
    if (!text) return;
    if (SpeechService *speech = m_plugins.getSpeech()) {
        const QString phrase = QString::fromUtf8(text);
        QMetaObject::invokeMethod(speech, [speech, phrase] { speech->speak(phrase); }, Qt::QueuedConnection);
    }
}

void Navit::speak() {
    if (Navigation *nav = m_plugins.getNavigation()) {
        if (const std::optional<Maneuver> next = nav->nextManeuver(); next && !next->spokenText.isEmpty()) {
            say(next->spokenText.toUtf8().constData());
        }
    }
}

int Navit::init() {
    m_w = 0;
    m_h = 0;

    qCInfo(lcCore, "enter graphics %p", &m_graphics);
    qCInfo(lcCore, "Initializing graphics");
    qCInfo(lcCore, "Setting Vehicle");
    use_vehicle();
    if (m_plugins.getMaps().all().empty())
        qCCritical(lcCore) << "There is no map. Please add one to \"mapsets\" in navit.json.";
    useMaps();
    resume_navigation();
    if (Router *router = m_plugins.getRoute()) {
        connect(router, &Router::statusChanged, this, &Navit::onRouteStatusChanged, Qt::DirectConnection);
        connect(
            router, &Router::routeChanged, this,
            [this](const std::shared_ptr<const RouteResult> &route) {
                m_displaylist.set_route(route);
                updateOtherRoutes();
            },
            Qt::DirectConnection);
        connect(router, &Router::routesChanged, this, &Navit::updateOtherRoutes, Qt::DirectConnection);
        /* not before the router is ready with what it does */
        connect(router, &Router::routesChanged, router, [this] { chooseSameWay(); }, Qt::QueuedConnection);
        connect(router, &Router::progressChanged, this, &Navit::onRouteProgressChanged, Qt::DirectConnection);
        connect(router, &Router::routesChanged, &m_signals, &NavitSignals::routesChanged, Qt::DirectConnection);
    }
    if (Navigation *nav = m_plugins.getNavigation()) nav->setImperial(m_config.imperial);
    qCInfo(lcCore, "Setting Center");
    if (const std::optional<GeoCoord> center = m_bookmarks.center()) {
        if (const std::optional<Point2i> position = from_geo(m_trans.pro(), *center)) m_trans.setCenter(*position);
    }

    set_cursor();

    m_ready |= 1;
    qCInfo(lcCore, "ready=%d", m_ready);
    if (m_ready == 3) draw_async(1);
    return 0;
}

/** Give the maps to everybody who doesn't ask for them each time */
void Navit::useMaps() {
    const MapCollection maps = m_plugins.getMaps();
    if (Router *router = m_plugins.getRoute()) {
        router->setMaps(maps, PackageRouting::of(maps));
        router->setProjection(m_trans.pro());
    }
    if (Tracking *tracking = m_plugins.getTracking()) {
        tracking->setMaps(maps);
        if (m_plugins.getRoute()) tracking->setRouter(m_plugins.getRoute());
    }

    m_alerts.setMaps(maps);

#ifdef NAVIT_ENABLE_TRAFFIC
    if (TrafficService *traffic = m_plugins.getTraffic()) traffic->setMaps(maps);
#endif
}

void Navit::openMaps(std::vector<MapOptions> maps) {
    CoreThread::run([this, maps = std::move(maps)] {
        if (m_is_shut_down) return;
        stopOpeningMaps();
        const auto canceled = std::make_shared<std::atomic<bool>>(false);
        m_opening_canceled = canceled;
        m_opening.start([this, maps, canceled] {
            const MapCollection opened = MapCollection::open(maps, getMaps(), canceled.get());
            CoreThread::run([this, opened, canceled] {
                if (*canceled) return;
                m_opening_canceled.reset();
                replaceMaps(opened);
            });
        });
    });
}

void Navit::stopOpeningMaps() {
    if (m_opening_canceled) *m_opening_canceled = true;
    m_opening_canceled.reset();
}

void Navit::setMaps(const MapCollection &maps) {
    CoreThread::run([this, maps] {
        /* there is no other thread any more, so this would be done by the one of the caller */
        if (m_is_shut_down) return;
        stopOpeningMaps();
        replaceMaps(maps);
    });
}

void Navit::replaceMaps(const MapCollection &maps) {
    const bool has_other_maps = m_plugins.getMaps() != maps;
    if (!has_other_maps && m_plugins.getMaps().problems() == maps.problems()) return;
    qCInfo(lcCore) << "Using" << maps.all().size() << "maps";
    if (has_other_maps) {
        /* a region that the user has switched off stays like that with its new build */
        MapCollection(maps).keepEnabled(m_plugins.getMaps());
        keepChosenWay();
    }
    m_plugins.setMaps(maps);
    if (has_other_maps) {
        /* it would continue with the old ones */
        m_displaylist.draw_cancel();
        useMaps();
    }
    emit m_signals.mapsChanged();
    requestDraw();
}

void Navit::setMapActive(Map map, bool active) {
    CoreThread::run([this, map, active]() mutable {
        map.setActive(active);
        if (Router *router = m_plugins.getRoute()) router->mapSwitched();
        emit m_signals.mapsChanged();
        requestDraw();
    });
}

void Navit::setShowOtherRoutes(bool show) {
    CoreThread::run([this, show] {
        if (std::exchange(m_show_other_routes, show) == show) return;
        updateOtherRoutes();
        requestDraw();
    });
}

/** The core draws them only for who has asked for them, it is a part of the time for each picture */
void Navit::updateOtherRoutes() {
    const Router *router = m_plugins.getRoute();
    if (!router) return;
    std::vector<std::shared_ptr<const RouteResult>> routes;
    if (m_show_other_routes && !m_shown_lines) routes = router->routes();
    m_displaylist.set_route_outdated(m_show_other_routes && !m_shown_lines && routes.empty());
    std::erase(routes, router->result());
    if (m_shown_lines) routes = {m_shown_lines};
    m_displaylist.set_other_routes(std::move(routes));
    if (m_show_other_routes) requestDraw();
}

void Navit::showLines(const std::vector<PointList> &lines) {
    CoreThread::run([this, lines] {
        if (lines.empty() && !m_shown_lines) return;
        std::shared_ptr<RouteResult> shown;
        for (const PointList &line : lines) {
            if (line.size() < 2) continue;
            if (!shown) shown = std::make_shared<RouteResult>();
            RouteSegment segment;
            segment.coords = line;
            shown->segments.push_back(std::move(segment));
        }
        m_shown_lines = std::move(shown);
        updateOtherRoutes();
        emit m_signals.routesChanged();
        if (m_ready == 3) requestDraw();
    });
}

QString Navit::getRecording() { return m_plugins.getVehicle() ? m_plugins.getVehicle()->recording() : QString(); }

void Navit::zoom_to_route(const QRect &viewport) {
    CoreThread::run([this, viewport] {
        const Router *router = m_plugins.getRoute();
        if (!router) return;
        std::optional<CoordRect> area;
        const auto add = [&](const Point2i &point, projection pro, int space = 0) {
            const Point2i p = pro == m_trans.pro() ? point : convert_projection(point, pro, m_trans.pro());
            for (const Point2i &c : {Point2i{p.x - space, p.y - space}, Point2i{p.x + space, p.y + space}}) {
                if (!area) area = CoordRect::at(c);
                area->extend(c);
            }
        };
        const RouteState state = router->state();
        std::vector<std::shared_ptr<const RouteResult>> routes = router->routes();
        if (m_shown_lines) {
            routes.clear();
            for (const RouteSegment &segment : m_shown_lines->segments) {
                for (const Point2i &p : segment.coords) add(p, m_shown_lines->pro);
            }
        }
        for (const std::shared_ptr<const RouteResult> &route : routes) {
            const bool current = route == state.route;
            if (!current && !m_show_other_routes) continue;
            /* the other ones only from where they are drawn, the start may be far behind the vehicle */
            for (const PointList &line :
                 route->geometryAhead(current ? state.progress : route->forkFrom(*state.route))) {
                for (const Point2i &p : line) add(p, route->pro);
            }
        }
        if (!area) {
            const std::vector<RouteWaypoint> destinations = router->destinations();
            for (const RouteWaypoint &waypoint : destinations) add(waypoint.point, waypoint.pro, 200);
            const std::optional<GeoCoord> vehicle = getVehicleState().knownPosition();
            const std::optional<Point2i> p = vehicle ? from_geo(m_trans.pro(), *vehicle) : std::nullopt;
            if (p && !destinations.empty()) add(*p, m_trans.pro(), 200);
        }
        if (!area) return;

        const Point2i middle{m_trans.width() / 2, m_trans.height() / 2};
        const QRect shown = viewport.isEmpty() ? QRect(0, 0, m_trans.width(), m_trans.height()) : viewport;
        const struct coord_rect rect = area->toMap();
        m_trans.setYaw(0);
        m_trans.setCenter({std::midpoint(rect.rl.x, rect.lu.x), std::midpoint(rect.rl.y, rect.lu.y)});
        const auto fits = [&](const struct coord &corner) {
            const std::optional<Point2i> p = m_trans.toScreen(m_trans.pro(), to_point2i(corner));
            /* with some space around it */
            return p && std::abs(p->x - middle.x) * 2.4 <= shown.width() &&
                   std::abs(p->y - middle.y) * 2.4 <= shown.height();
        };
        long scale = 16;
        for (m_trans.setScale(scale); scale < 1 << 20 && !(fits(rect.lu) && fits(rect.rl)); m_trans.setScale(scale))
            scale += scale / 16;
        const QPoint to = shown.center();
        transformView(middle, {to.x(), to.y()}, 1, 0);
    });
}

/**
 * Change the current zoom level
 *
 * @param navit The navit instance
 * @param center The point where to center the map, including its projection
 * @returns nothing
 */
void Navit::set_center(struct pcoord *center, int set_timeout_) {
    CoreThread::run([this, center = *center, set_timeout_] {
        m_trans.setCenter(convert_projection({center.x, center.y}, center.pro, m_trans.pro()));
        if (set_timeout_) set_timeout();
        requestDraw();
    });
}

void Navit::set_center_coord_screen(struct coord *c, struct point *p, int set_timeout_) {
    m_trans.setCenter(to_point2i(*c));
    update_transformation(m_trans, {m_trans.width() / 2, m_trans.height() / 2}, to_point2i(*p));
    if (set_timeout_) set_timeout();
}

LayoutCursor *Navit::get_layout_cursor(const QString &name) {
    for (LayoutCursor &cursor : getCurrentLayout()->getCursors()) {
        if (cursor.getName() == name) {
            return &cursor;
        }
    }
    return nullptr;
}
/** Let the vehicle use the cursor of the current layout that has the same name as the one before, or the first one */
void Navit::set_cursor() {
    Vehicle *vehicle = m_plugins.getVehicle();
    if (!vehicle) return;
    LayoutCursor *cursor = get_layout_cursor(vehicle->getCursorName());
    if (!cursor && m_layout_current && !getCurrentLayout()->getCursors().empty())
        cursor = &getCurrentLayout()->getCursors().front();
    vehicle->set_cursor(cursor, 0);
}

/**
 * @brief Calculates the position of the cursor on the screen.
 *
 * @param this_ The navit object
 * @param p Receives the screen coordinates for the cursor
 * @param keep_orientation Whether to maintain the current map orientation. If false, the map will be
 * rotated so that the bearing of the vehicle is up.
 * @param dir Receives the new map orientation as requested by `screen_orientation` (can be `nullptr`)
 *
 * @return Always 1
 */
int Navit::get_cursor_pnt(struct point *p, int keep_orientation, int *dir) {
    assert(m_plugins.getVehicle());

    int width = m_trans.width(), height = m_trans.height();

    float offset = m_config.radius;  // Cursor offset from the center of the screen (percent).

    qCDebug(lcCore, "width=%d height=%d", width, height);

    const int orientation = m_orientation;
    if (orientation == -1 || keep_orientation) {
        p->x = 50 * width / 100;
        p->y = (50 + offset) * height / 100;
        if (dir) *dir = keep_orientation ? orientation : getDirection(m_plugins.getVehicle());
    }
    else {
        int mdir;
        if (Tracking *tracking = m_plugins.getTracking(); tracking && m_is_tracking) {
            mdir = static_cast<int>(tracking->current().direction) - orientation;
        }
        else {
            mdir = getDirection(m_plugins.getVehicle()) - orientation;
        }

        p->x = (50 - offset * sin(M_PI * mdir / 180.)) * width / 100;
        p->y = (50 + offset * cos(M_PI * mdir / 180.)) * height / 100;
        if (dir) *dir = orientation;
    }

    qCDebug(lcCore, "x=%d y=%d, offset=%f", p->x, p->y, offset);

    return 1;
}

coord Navit::get_vehicle_cursor_coords(Vehicle *vehicle) {
    const coord_geo position = getPosition(vehicle);
    const Point2i p = from_geo(m_trans.pro(), {.lat = position.lat, .lng = position.lng}).value_or(Point2i{});
    return {p.x, p.y};
}

/**
 * @brief Recalculates the map view so that the vehicle cursor is visible
 *
 * This function recalculates the parameters which control the visible map area, zoom and orientation. The
 * caller is responsible for redrawing the map after the function returns.
 *
 * If the vehicle supplies a {@code position_valid} attribute and it is {@code attr_position_valid_invalid},
 * the map position is not changed.
 *
 * @param this_ The navit object
 * @param autozoom Whether to set zoom based on current speed. If false, current zoom will be maintained.
 * @param keep_orientation Whether to maintain the current map orientation. If false, the map will be rotated
 * so that the bearing of the vehicle is up.
 */
void Navit::set_center_cursor(int autozoom_, int keep_orientation) {
    int dir;
    struct point pn;
    if (!m_plugins.getVehicle()) {
        return;
    }
    /* the tracking has no new position of a vehicle that stands, but it is still known where that is */
    if (!isPositionValid(m_plugins.getVehicle()) && !getVehicleState().valid) return;

    coord cursorPosition = get_vehicle_cursor_coords(m_plugins.getVehicle());
    get_cursor_pnt(&pn, keep_orientation, &dir);
    m_trans.setYaw(dir);
    set_center_coord_screen(&cursorPosition, &pn, 0);
    if (autozoom_) {
        autozoom(&cursorPosition, getSpeed(m_plugins.getVehicle()));
    }
}

/**
 * @brief Drags (moves) the map
 *
 * Drags (moves) the map from origin point to the destination point
 *
 * @param navit The navit instance
 * @param origin The point point where the drag starts
 * @param destination The point where to map should be dragged to
 * @returns nothing
 */

void Navit::drag_map(struct point *origin, struct point *destination) {
    update_transformation(m_trans, to_point2i(*origin), to_point2i(*destination));
    m_graphics.draw_drag(destination);
    m_trans_cursor = m_trans;
    m_graphics.overlay_disable(0);
    set_timeout();
    requestDraw();
}

void Navit::transformView(Point2i from, Point2i to, double zoom, int rotation) {
    if (!(zoom > 0)) return;
    CoreThread::run([=, this] {
        const std::optional<Point2i> place = m_trans.toMap(from);
        if (zoom != 1) {
            if (m_autozoom_active) m_autozoom_paused = 10;
            m_trans.setScale(
                std::clamp(std::lround(m_trans.scale() / zoom), long(m_config.zoom_min), long(m_config.zoom_max)));
        }
        if (rotation) {
            const int yaw = ((m_trans.yaw() - rotation) % 360 + 360) % 360;
            m_trans.setYaw(yaw);
            m_orientation = yaw;
            emit m_signals.orientationChanged(yaw);
        }
        const std::optional<Point2i> now = m_trans.toMap(to);
        if (place && now) {
            const Point2i center = m_trans.center();
            m_trans.setCenter(
                restrict_map_center_to_world_boundingbox({center.x + place->x - now->x, center.y + place->y - now->y}));
        }
        m_trans_cursor = m_trans;
        set_timeout();
        requestDraw();
    });
}

/**
 * @brief Recenters the map so that the vehicle cursor is visible
 *
 * This function first calls {@code navit_set_center_cursor()} to recalculate the map display, then
 * triggers a redraw of the map.
 *
 *@param this_ The navit object
 */
void Navit::set_center_cursor_draw() {
    CoreThread::run([=, this] {
        set_center_cursor(1, 0);
        if (m_ready == 3) draw_async(1);
    });
}

void Navit::set_center_screen(struct point *p, int set_timeout) {
    const std::optional<Point2i> c = m_trans.toMap(to_point2i(*p));
    if (!c) return;
    struct pcoord pc = {m_trans.pro(), c->x, c->y};
    set_center(&pc, set_timeout);
}

void Navit::setFollowVehicle(bool follow) {
    /* a zoom by hand was for what was shown until now */
    if (follow) m_autozoom_paused = 0;
    if (Vehicle *vehicle = m_plugins.getVehicle()) vehicle->setFollowCursor(follow);
    if (m_follow_vehicle == follow) return;
    m_follow_vehicle = follow;
    emit m_signals.followCursorChanged(follow);
}

void Navit::setTracking(bool tracking) {
    if (m_is_tracking == tracking) return;
    m_is_tracking = tracking;
    emit m_signals.trackingChanged(tracking);
}

void Navit::setAutozoomActive(bool active) {
    if (m_autozoom_active == active) return;
    m_autozoom_active = active;
    emit m_signals.autozoomChanged(active);
}

void Navit::setOrientation(int orientation) {
    int yaw = 0;
    if (orientation != -1)
        yaw = orientation;
    else if (m_plugins.getVehicle())
        yaw = getDirection(m_plugins.getVehicle());
    m_trans.setYaw(yaw);
    if (m_orientation == orientation) return;
    m_orientation = orientation;
    requestDraw();
    emit m_signals.orientationChanged(orientation);
}

/** @return The layout, or `nullptr` if there is none with this name */
Layout *Navit::get_layout_by_name(const QString &name) {
    const auto it = std::ranges::find_if(m_layouts, [&](const auto &layout) { return layout->getName() == name; });
    return it == m_layouts.end() || name.isEmpty() ? nullptr : it->get();
}

Layout *Navit::getCurrentLayout() { return m_layout_current; }

std::vector<Layout *> Navit::getLayouts() {
    std::vector<Layout *> ret;
    for (const std::unique_ptr<Layout> &layout : m_layouts) ret.push_back(layout.get());
    return ret;
}

void Navit::setLayerActive(const QString &name, bool active) {
    CoreThread::run([this, name, active] {
        if (!m_layout_current) return;
        for (LayoutLayer &layer : getCurrentLayout()->getLayers()) {
            if (layer.getName() == name) layer.setActive(active);
        }
        emit m_signals.layersChanged();
        requestDraw();
    });
}

/**
 * Load all layouts. If there are several with the same name the one from the folder of the user is used.
 */
void Navit::load_layouts() {
    for (const QString &file : NavitPaths::findConfigFiles(QStringLiteral("navit_layout_*.json"))) {
        auto layout = std::make_unique<Layout>();
        QString error;
        if (!ConfigLoader::loadLayout(file, *layout, &error)) {
            qCWarning(lcCore) << "Failed to load layout" << file << ":" << error;
            continue;
        }
        if (get_layout_by_name(layout->getName())) {
            qCDebug(lcCore) << "Already have the layout" << layout->getName() << ", ignoring" << file;
            continue;
        }
        m_layouts.push_back(std::move(layout));
    }
    if (m_layouts.empty()) {
        qCWarning(lcCore) << "There is no layout (navit_layout_*.json), the map will be empty";
        m_layouts.push_back(std::make_unique<Layout>());
    }

    m_layout_current = get_layout_by_name(m_config.default_layout);
    if (m_layout_current) return;
    if (!m_config.default_layout.isEmpty())
        qCWarning(lcCore) << "The default layout" << m_config.default_layout << "doesn't exist";
    const auto active = std::ranges::find_if(m_layouts, [](const auto &layout) { return layout->getActive() != 0; });
    m_layout_current = active == m_layouts.end() ? m_layouts.front().get() : active->get();
}

/** The position of a vehicle for the router if it isn't matched to a street */
static TrackingUpdate untracked_position(const VehicleFix &fix, const struct pcoord &position) {
    TrackingUpdate ret;
    ret.rawFix = fix;
    ret.validity = TrackingValidity::Valid;
    ret.snappedMapCoord = {position.x, position.y};
    ret.pro = position.pro;
    ret.speed = fix.speed;
    ret.direction = fix.direction;
    return ret;
}

static TunnelDrive::Time toTunnelTime(std::chrono::steady_clock::time_point time) {
    return std::chrono::duration_cast<TunnelDrive::Time>(time.time_since_epoch());
}

static int coord_not_set(struct coord c) { return !(c.x || c.y); }

/**
 * Toggle the cursor update : refresh the map each time the cursor has moved (instead of only when it reaches a border)
 *
 * @param this_ The navit instance
 * @param nv vehicle to draw
 * @param pnt Screen coordinates of the vehicle. If nullptr, position stored in nv is used.
 * @returns nothing
 */

void Navit::draw_vehicle(Vehicle *vehicle, struct point *pnt) {
    struct point cursor_pnt;
    enum projection pro;

    coord cursorCoord = get_vehicle_cursor_coords(vehicle);

    if (m_blocked || coord_not_set(cursorCoord)) return;
    if (pnt)
        cursor_pnt = *pnt;
    else {
        pro = m_trans_cursor.pro();
        if (!pro) return;
        const std::optional<Point2i> cursor = m_trans_cursor.toScreen(pro, to_point2i(cursorCoord));
        if (!cursor) return;
        cursor_pnt = to_point(*cursor);
    }
    vehicle->draw(&m_graphics, &cursor_pnt, getDirection(vehicle) - m_trans_cursor.yaw(), getSpeed(vehicle));
}
/**
 * @brief Called when the position of a vehicle changes.
 *
 * This function is called when the position of any configured vehicle changes and triggers all actions
 * that need to happen in response, such as:
 * <ul>
 * <li>Switching between day and night layout (based on the new position timestamp)</li>
 * <li>Updating position, bearing and speed of {@code nv} with the data of the active vehicle
 * (which may be different from the vehicle reporting the update)</li>
 * <li>Telling others about it, see NavitSignals::vehicleMoved()</li>
 * <li>Triggering an update of the vehicle's position on the map and, if needed, an update of the
 * visible map area ad orientation</li>
 * <li>Logging a new track point, if enabled</li>
 * <li>Updating the position on the route</li>
 * <li>Stopping navigation if the destination has been reached</li>
 * </ul>
 *
 * This is done on the core thread, which draws the vehicle and calculates the route.
 */
void Navit::updateVehiclePosition(Vehicle *vehicle, const VehicleFix &fix) {
    const auto time = std::chrono::steady_clock::now();
    if (Tracking *tracking = getActiveTracking(vehicle)) {
        tracking->setProfile(m_vehicleprofile);
        tracking->setProjection(m_trans_cursor.pro());
        const bool isEstimating = m_tunnel.isEstimating();
        if (m_config.tracking.tunnels && !m_tunnel.canUse(fix, toTunnelTime(time), [this] {
                return only_way(m_plugins.getRoute(), *m_plugins.getTracking());
            })) {
            if (!isEstimating) estimatePosition();
            return;
        }
        tracking->update(fix);
    }
    useVehiclePosition(vehicle, fix, time);
    const Tracking *tracking = getActiveTracking(vehicle);
    if (tracking && isPositionValid(vehicle) && fix.speed >= TunnelDrive::minSpeed) {
        m_tunnel.setPosition(fix, toTunnelTime(time), is_on_route(m_plugins.getRoute(), *tracking));
        m_tunnel_timer.start(TunnelDrive::lostAfter.count(), false);
    }
    else {
        m_tunnel.reset();
        m_tunnel_timer.stop();
    }
}

/**
 * Go on without a position if the vehicle is in a tunnel, or directly before it
 *
 * Is called when the last position is too old or when the next one can't be used, and then regularly.
 */
void Navit::estimatePosition() {
    Vehicle *vehicle = m_plugins.getVehicle();
    Tracking *tracking = vehicle ? getActiveTracking(vehicle) : nullptr;
    if (!m_config.tracking.tunnels || !tracking) {
        m_tunnel.reset();
        return;
    }
    const auto time = std::chrono::steady_clock::now();
    const auto find = [&] { return only_way(m_plugins.getRoute(), *tracking); };
    const bool wasEstimating = m_tunnel.isEstimating();
    const Router *router = m_plugins.getRoute();
    if (wasEstimating && router && m_tunnel.route() != router->result()->number)
        m_tunnel.changeWay(toTunnelTime(time), find);
    if (const std::optional<EstimatedPosition> estimate = m_tunnel.estimate(toTunnelTime(time), find)) {
        m_tunnel_timer.start(TunnelDrive::interval.count(), false);
        tracking->useEstimate(*estimate);
        useVehiclePosition(vehicle, tracking->current().rawFix, time, &*estimate);
    }
    else if (wasEstimating) {
        qCInfo(lcCore) << "The position in the tunnel isn't known any more";
        const VehicleFix lost{.valid = false, .fixType = 0};
        tracking->update(lost);
        useVehiclePosition(vehicle, lost, time);
    }
}

/**
 * Show a position that was matched to a street, and use it for the route
 *
 * @param estimate If this isn't a position but only where the vehicle probably is
 */
void Navit::useVehiclePosition(
    Vehicle *vehicle, const VehicleFix &fix, std::chrono::steady_clock::time_point time,
    const EstimatedPosition *estimate) {
    struct pcoord cursor_pc;
    Tracking *tracking = getActiveTracking(vehicle);
    enum projection pro = m_trans_cursor.pro();

    /* also needed if the map is drawn by another renderer */
    if (m_ready & 1) layout_switch();

    const bool valid_position = isPositionValid(vehicle);
    if (Navigation *navigation = m_plugins.getNavigation())
        navigation->setSpeed(
            valid_position ? getSpeed(vehicle) : 0,
            std::chrono::duration_cast<Navigation::Time>(time.time_since_epoch()));
    if (!valid_position) {
        /* It doesn't move, or it isn't known where it is any more. A vehicle that doesn't move is still close to the
         * last position of the tracking, also if the position was lost since then. */
        const bool valid = tracking && tracking->current().validity == TrackingValidity::Static;
        /* who stops in front of a place has seen it */
        NavitVehicleState standing;
        if (valid) findAlert(standing, time);
        std::unique_lock lock(m_vehicle_state_mutex);
        const bool changed = m_vehicle_state.speed != 0 || m_vehicle_state.valid != valid ||
                             m_vehicle_state.alert.has_value() ||
                             (valid && m_vehicle_state.country != standing.country);
        if (valid) m_vehicle_state.country = standing.country;
        m_vehicle_state.speed = 0;
        m_vehicle_state.alert.reset();
        m_vehicle_state.valid = valid;
        m_vehicle_state.time = time;
        lock.unlock();
        if (changed) emit m_signals.vehicleMoved();
        if (Router *router = m_plugins.getRoute(); router && valid) router->setStanding();
        return;
    }
    coord cursorCoord = get_vehicle_cursor_coords(vehicle);

    cursor_pc.x = cursorCoord.x;
    cursor_pc.y = cursorCoord.y;
    cursor_pc.pro = pro;
    const TrackingUpdate position = tracking ? tracking->current() : untracked_position(fix, cursor_pc);
    if (Router *router = m_plugins.getRoute()) router->setPositionFromTracking(position, true);
    if (!estimate) followPausedTrip(position);
    if (m_ready == 3) {
        const std::optional<Point2i> cursor = m_trans_cursor.toScreen(pro, to_point2i(cursorCoord));
        struct point cursor_pnt = cursor ? to_point(*cursor) : point{};
        const bool visible = cursor && m_trans_cursor.isOnScreen(*cursor, m_config.border);
        if (m_follow_vehicle && vehicle->getFollowCursor() <= vehicle->getFollow() &&
            (vehicle->getFollowCursor() == 1 || !visible))
            set_center_cursor_draw();
        else if (cursor)
            draw_vehicle(vehicle, &cursor_pnt);

        if (vehicle->getFollowCursor() > 1)
            vehicle->setFollowCursor(vehicle->getFollowCursor() - 1);
        else
            vehicle->setFollowCursor(vehicle->getFollow());
    }
    {
        NavitVehicleState state{
            .valid = true,
            .position = getPosition(vehicle),
            .direction = getDirection(vehicle),
            .speed = getSpeed(vehicle),
            .estimated = estimate != nullptr,
            .time = time};
        findWayAhead(state);
        if (estimate && !state.progress) state.ahead = estimate->ahead;
        findAlert(state, time);
        std::lock_guard lock(m_vehicle_state_mutex);
        m_vehicle_state = std::move(state);
    }
    emit m_signals.vehicleMoved();

    /* The trip only ends where the vehicle really is */
    if (estimate) return;
    /* Finally, if we reached our destination, stop navigation. */
    if (Router *router = m_plugins.getRoute()) {
        switch (router->destinationReached()) {
            case 1:
                remove_waypoint();
                break;
            case 2:
                /* the driver may only have looked at the route to a place that is here */
                if (m_trip_started)
                    set_destination(nullptr, nullptr, 0);
                else
                    restoreTrip();
                break;
        }
    }
}

/** Has to be called from the core thread, after the route and the tracking have got the position */
void Navit::findWayAhead(NavitVehicleState &state) {
    const std::optional<Point2i> position =
        from_geo(projection_mg, {.lat = state.position.lat, .lng = state.position.lng});
    if (!position) return;
    const Router *router = m_plugins.getRoute();
    const std::optional<RouteState> route = router ? std::optional(router->state()) : std::nullopt;
    Vehicle *vehicle = m_plugins.getVehicle();
    const Tracking *tracking = vehicle ? getActiveTracking(vehicle) : nullptr;
    WayAhead way = find_way_ahead(
        *position, state.direction, state.speed, route ? &*route : nullptr, tracking ? &tracking->current() : nullptr,
        tracking ? tracking->currentStreetCoords() : std::span<const Point2i>());
    state.ahead = std::move(way.line);
    state.progress = way.progress;
    state.lead = way.lead;
    const Navigation *navigation = m_plugins.getNavigation();
    state.maneuvers = way.progress && navigation ? navigation->placesAhead(*route->route, *way.progress)
                                                 : std::vector<ManeuverPlace>();
}

/**
 * Look what the driver should know, and tell him
 *
 * Has to be called from the core thread, after findWayAhead(). It only looks at what another thread has found before.
 */
void Navit::findAlert(NavitVehicleState &state, std::chrono::steady_clock::time_point time) {
    Vehicle *vehicle = m_plugins.getVehicle();
    const Tracking *tracking = vehicle ? getActiveTracking(vehicle) : nullptr;
    if (!tracking) return;
    state.country = tracking->current().countryId;
    const Router *router = m_plugins.getRoute();
    const std::optional<RouteState> route =
        is_on_route(router, *tracking) ? std::optional(router->state()) : std::nullopt;
    state.alert = m_alerts.update(
        tracking->current(), route ? route->route : nullptr, route ? route->progress : RouteProgress(),
        tracking->currentStreetCoords(), m_vehicleprofile,
        std::chrono::duration_cast<DriverAlerts::Time>(time.time_since_epoch()));
    if (!state.alert || m_alerts.isSaid(state.alert->number)) return;
    Navigation *navigation = m_plugins.getNavigation();
    if (navigation && getAlertSettings().voice && !navigation->announceAlert(*state.alert)) return;
    m_alerts.setSaid(state.alert->number);
}

AlertSettings Navit::getAlertSettings() const {
    std::lock_guard lock(m_alert_settings_mutex);
    return m_alert_settings;
}

/** Has to be called from the core thread, or before it has started */
void Navit::useAlertSettings(const AlertSettings &settings) {
    {
        std::lock_guard lock(m_alert_settings_mutex);
        if (m_alert_settings == settings) return;
        m_alert_settings = settings;
    }
    m_alerts.setSettings(settings);
    emit m_signals.alertSettingsChanged();
}

void Navit::setAlertSettings(const AlertSettings &settings) {
    CoreThread::run([this, settings] {
        useAlertSettings(settings);
        /* nobody waits for the disk */
        m_opening.start([this, settings] { m_bookmarks.setAlertSettings(settings); });
    });
}

/** The vehicle takes another way if there is another route. Its next position would be too late for that. */
void Navit::updateWayAhead() {
    /* only this thread changes it */
    NavitVehicleState state = getVehicleState();
    if (!state.valid) return;
    const std::optional<RouteProgress> progress = state.progress;
    findWayAhead(state);
    if (state.progress == progress) return;
    {
        std::lock_guard lock(m_vehicle_state_mutex);
        m_vehicle_state = std::move(state);
    }
    emit m_signals.vehicleMoved();
}

/**
 * Set the position of the vehicle
 *
 * The simulated vehicle is moved there. If the position comes from a receiver this is only the start of the route, and
 * the place where the vehicle is assumed to be until the receiver knows better.
 *
 * @param navit The navit instance
 * @param c The coordinate to set as position
 * @returns nothing
 */

void Navit::set_position(struct pcoord *c) {
    CoreThread::run([this, position = *c]() mutable {
        const GeoCoord geo = to_geo(position.pro, Point2i{position.x, position.y});
        const coord_geo place{.lng = geo.lng, .lat = geo.lat};
        Vehicle *vehicle = m_plugins.getVehicle();
        if (Tracking *tracking = m_plugins.getTracking()) tracking->forgetWay();
        if (!vehicle || !vehicle->placeAt(place)) {
            std::unique_lock lock(m_vehicle_state_mutex);
            if (!m_vehicle_state.valid) {
                m_vehicle_state.position = place;
                lock.unlock();
                emit m_signals.vehicleMoved();
            }
        }
        /* after the vehicle, which has a direction and would only start the route in that one */
        if (Router *router = m_plugins.getRoute()) {
            router->setPosition({position.x, position.y}, position.pro, true);
        }
        requestDraw();
    });
}

/** Has to be called from the core thread, which calculates the route and matches the position to the streets */
void Navit::useVehicleProfile(const VehicleProfile &profile) {
    if (m_vehicleprofile == &profile) return;
    qCInfo(lcCore) << "Using the vehicle profile" << profile.name;
    m_vehicleprofile = &profile;
    if (Tracking *tracking = m_plugins.getTracking()) tracking->setProfile(&profile);
    if (Router *router = m_plugins.getRoute()) router->setProfile(&profile);
#ifdef NAVIT_ENABLE_TRAFFIC
    if (TrafficService *traffic = m_plugins.getTraffic()) traffic->refresh();
#endif
    emit m_signals.vehicleProfileChanged();
}

bool Navit::setVehicleProfile(const QString &name) {
    for (const VehicleProfile &profile : m_vehicleprofiles) {
        if (profile.name != name) continue;
        CoreThread::run([this, &profile] { useVehicleProfile(profile); });
        return true;
    }
    return false;
}

/** Has to be called from the core thread, which calculates the route */
void Navit::useRouteOptions(const RouteOptions &options) {
    if (getRouteOptions() == options) return;
    m_route_options = options;
    m_chosen_way.reset();
    if (Router *router = m_plugins.getRoute()) router->setOptions(options);
    emit m_signals.routeOptionsChanged();
}

void Navit::chooseRoute(quint64 number) {
    CoreThread::run([this, number] {
        Router *router = m_plugins.getRoute();
        m_chosen_way.reset();
        if (router && !router->chooseRoute(number)) qCInfo(lcCore) << "The chosen route isn't available any more";
    });
}

void Navit::setAvoided(RoadKind kind, bool avoid) {
    CoreThread::run([this, kind, avoid] {
        RouteOptions options = getRouteOptions();
        options.avoid.setFlag(kind, avoid);
        useRouteOptions(options);
        m_bookmarks.setRouteOptions(options);
    });
}

/** The map changes at once, nobody waits for the disk. See the voice in the constructor. */
void Navit::setShowBuildings(bool show) {
    if (isShowingBuildings() == show) return;
    m_show_buildings = show;
    emit m_signals.showBuildingsChanged();
    m_opening.start([this, show] { m_bookmarks.setShowBuildings(show); });
}

/** Everything takes this over at once, see the voice in the constructor for the saving */
void Navit::setMapDetails(Performance::Details details) {
    if (m_performance.details() == details) return;
    m_performance.setDetails(details);
    m_opening.start([this, details] { m_bookmarks.setMapDetails(Performance::toString(details)); });
}

/** The map does the rest, see PerformanceState */
void Navit::usePerformance() {
    FileCache::instance()->setCapacity(static_cast<std::size_t>(m_performance.values().map_cache_mb) << 20);
    if (!m_show_buildings.load()) emit m_signals.showBuildingsChanged();
}

/** Prepare everything for the vehicle of m_plugins, which is new */
void Navit::use_vehicle() {
    Vehicle *vehicle = m_plugins.getVehicle();
    if (vehicle) {
        {
            std::lock_guard lock(m_vehicle_state_mutex);
            m_vehicle_name = vehicle->getName();
        }
        connect(vehicle, &Vehicle::positionUpdated, vehicle, [this, vehicle](const VehicleFix &fix) {
            updateVehiclePosition(vehicle, fix);
        });
        set_cursor();
        const QString profile = vehicle->getProfileName();
        if (setVehicleProfile(profile)) return;
        if (profile == "car_avoid_tolls" && setVehicleProfile("car")) {
            /* this profile was part of Navit before there were options for the route */
            qCWarning(lcCore)
                << "There is no vehicle profile" << profile << "any more, the vehicle" << vehicle->getName()
                << "uses the profile \"car\". Tolls are avoided by the option \"avoid\" of the route now.";
            if (!m_bookmarks.routeOptions()) useRouteOptions({getRouteOptions().avoid | RoadKind::Toll});
            return;
        }
    }
    if (m_vehicleprofile) return; /* keep the last one */
    if (!setVehicleProfile("car") && !m_vehicleprofiles.empty()) useVehicleProfile(m_vehicleprofiles.front());
}

bool Navit::setVehicle(const QString &name) {
    const QList<const NavitVehicleConfig *> configs = m_plugins.vehicleConfigs();
    const auto config = std::ranges::find(configs, name, &NavitVehicleConfig::name);
    if (config == configs.end()) return false;
    NavitVehicleFactory *factory = PluginLoader::findVehicle(**config);
    if (!factory) return false;
    CoreThread::run([this, config = *config, factory] {
        if (getVehicleName() == config->name) return;
        qCInfo(lcCore) << "Using the vehicle" << config->name;
        m_plugins.setVehicle(*config, *factory);
        if (Tracking *tracking = m_plugins.getTracking()) tracking->startAgain();
        {
            /* the last position is shown until there is a new one */
            std::lock_guard lock(m_vehicle_state_mutex);
            m_vehicle_state.valid = false;
            m_vehicle_state.estimated = false;
            m_vehicle_state.speed = 0;
        }
        m_tunnel.reset();
        m_tunnel_timer.stop();
        use_vehicle();
        requestDraw();
        emit m_signals.vehicleChanged();
        emit m_signals.vehicleMoved();
    });
    return true;
}

QString Navit::getVehicleName() const {
    std::lock_guard lock(m_vehicle_state_mutex);
    return m_vehicle_name;
}

QStringList Navit::getVehicleNames() const {
    QStringList ret;
    for (const NavitVehicleConfig *config : m_plugins.vehicleConfigs()) ret << config->name;
    return ret;
}

const Transform *Navit::get_trans() const {
    Q_ASSERT(CoreThread::isCurrent());
    return &m_trans;
}

const Transform &Navit::getDrawnView() const {
    Q_ASSERT(CoreThread::isCurrent());
    return m_trans_cursor;
}

Router *Navit::get_route() { return m_plugins.getRoute(); }

Navigation *Navit::get_navigation() { return m_plugins.getNavigation(); }

SpeechService *Navit::get_speech() { return m_plugins.getSpeech(); }

/**
 * @brief Use the layout for the night if it is dark or the vehicle is in a tunnel, and the one for the day otherwise
 *
 * The position of the sun is only checked once per minute.
 */
void Navit::layout_switch() {
    Vehicle *vehicle = m_plugins.getVehicle();
    if (!m_config.auto_switch || !vehicle) return;
    const QString day_layout = getCurrentLayout()->getDaylayout(), night_layout = getCurrentLayout()->getNightlayout();

    if (m_config.tunnel_nightlayout) {
        if (Tracking *tracking = m_plugins.getTracking(); tracking && tracking->current().inTunnel) {
            if (m_layout_before_tunnel.isEmpty() && !night_layout.isEmpty()) {
                const QString current = getCurrentLayout()->getName();
                if (!set_layout_by_name(night_layout)) m_layout_before_tunnel = current;
            }
            return;
        }
        if (!m_layout_before_tunnel.isEmpty()) {
            set_layout_by_name(m_layout_before_tunnel);
            m_layout_before_tunnel.clear();
            return;
        }
    }
    const QDateTime time = QDateTime::fromString(vehicle->getIso8601Time(), Qt::ISODate).toUTC();
    if (!time.isValid() || !isPositionValid(vehicle)) return;
    const qint64 seconds = time.toSecsSinceEpoch();
    if (std::abs(seconds - m_layout_switch_time) < 60) return;
    m_layout_switch_time = seconds;

    const QDate date = time.date();
    const coord_geo position = vehicle->getPosition();
    const SunTimes sun =
        sun_times(date.year(), date.month(), date.day(), position.lng, position.lat, m_config.sunrise_degrees);
    if (sun.kind != SunTimes::Kind::normal) {
        qCDebug(lcCore, "near the pole sun never rises/sets, so we should never switch profiles");
        return;
    }
    const bool is_day = sun.is_up(time.time().msecsSinceStartOfDay() / 3600000.0);
    qCDebug(lcCore, "sunrise %.2f, sunset %.2f, day %d", sun.rise, sun.set, is_day);
    /* What somebody has chosen meanwhile stays until then, also the dark layout at noon */
    if (m_is_day == is_day) return;
    m_is_day = is_day;
    if (const QString &layout = is_day ? day_layout : night_layout; !layout.isEmpty()) set_layout_by_name(layout);
}

/** @return 0, or -1 if there is no layout with this name */
int Navit::set_layout_by_name(const QString &name) {
    Layout *layout = get_layout_by_name(name);
    if (!layout) {
        qCWarning(lcCore) << "There is no layout" << name;
        return -1;
    }
    if (m_layout_current == layout) return 0;
    CoreThread::run(
        [&] {
            m_layout_current = layout;
            m_graphics.font_destroy_all();
            set_cursor();
            emit m_signals.layoutChanged();
        },
        true);
    requestDraw();
    return 0;
}

/**
 * @brief Get the tracking that provides the position of a vehicle
 *
 * @return The tracking, or `nullptr` if the position reported by the vehicle has to be used
 */
Tracking *Navit::getActiveTracking(Vehicle *vehicle) {
    /* tracking can't match the position to a street without a vehicle profile */
    if (m_plugins.getVehicle() != vehicle || !m_is_tracking || !m_vehicleprofile) return nullptr;
    return m_plugins.getTracking();
}
bool Navit::isPositionValid(Vehicle *vehicle) {
    if (Tracking *tracking = getActiveTracking(vehicle)) {
        return tracking->current().validity == TrackingValidity::Valid;
    }
    return vehicle->isPositionValid();
}
coord_geo Navit::getPosition(Vehicle *vehicle) {
    if (Tracking *tracking = getActiveTracking(vehicle)) {
        const GeoCoord &g = tracking->current().snappedCoord;
        return {static_cast<float>(g.lng), static_cast<float>(g.lat)};
    }
    return vehicle->getPosition();
}
double Navit::getSpeed(Vehicle *vehicle) {
    if (Tracking *tracking = getActiveTracking(vehicle)) {
        return tracking->current().speed;
    }
    return vehicle->getSpeed();
}
double Navit::getDirection(Vehicle *vehicle) {
    if (Tracking *tracking = getActiveTracking(vehicle)) {
        return tracking->current().direction;
    }
    return vehicle->getDirection();
}

NavitVehicleState Navit::getVehicleState() const {
    std::lock_guard lock(m_vehicle_state_mutex);
    return m_vehicle_state;
}
/**
 * @brief Blocks or unblocks redraw operations.
 *
 * The {@code block} parameter specifies the operation to carry out:
 *
 * {@code block > 0} cancels all draw operations in progress and blocks future operations. It sets flag 1 of the
 * {@code blocked} member. If draw operations in progress were canceled, flag 2 is also set.
 *
 * {@code block = 0} unblocks redraw operations, resetting {@code blocked} to 0. If flag 2 was previously set,
 * indicating that draw operations had been previously canceled, a redraw is triggered.
 *
 * {@code block < 0} unblocks redraw operations and forces a redraw. As above, {@code blocked} is reset to 0.
 *
 * @param this_ The navit instance
 * @param block The operation to perform, see description
 *
 * @return {@code true} if a redraw operation was triggered, {@code false} if not
 */
int Navit::block(int block) {
    int ret = 0;
    CoreThread::run(
        [&] {
            if (block > 0) {
                m_blocked |= 1;
                if (m_displaylist.draw_cancel()) m_blocked |= 2;
                return;
            }
            ret = (m_blocked & 2) || block < 0;
            m_blocked = 0;
            if (ret) requestDraw();
        },
        true);
    return ret;
}

/**
 * @brief Returns whether redraw operations are currently blocked.
 */
int Navit::get_blocked() { return m_blocked; }

void Navit::shutdown() {
#ifdef NAVIT_USE_MAP_MANAGER
    m_map_manager.reset();
    m_voice_manager.reset();
#endif
    QThread *caller = QThread::currentThread();
    CoreThread::run(
        [this] {
            m_is_shut_down = true;
            stopOpeningMaps();
            m_alerts.stop();
            /* closes its connections and the recorded track, which belong to the core thread */
            m_plugins.destroyVehicle();
        },
        true);
    /* the core doesn't call it any more */
    m_map_swapper.reset();
    m_opening.waitForDone();
#ifdef NAVIT_ENABLE_TRAFFIC
    if (TrafficService *traffic = m_plugins.getTraffic()) {
        traffic->stopProviders();
        CoreThread::run([traffic, caller] { traffic->moveToThread(caller); }, true);
    }
#endif
    if (Router *router = m_plugins.getRoute()) {
        router->cancel();
        router->waitForIdle();
        CoreThread::run([router, caller] { router->moveToThread(caller); }, true);
    }
    if (Navigation *nav = m_plugins.getNavigation()) {
        CoreThread::run([nav, caller] { nav->moveToThread(caller); }, true);
    }
    CoreThread::stop();
}

Navit::~Navit() {
    qCDebug(lcCore, "enter %p", this);
    shutdown();
    m_displaylist.draw_cancel();

    m_bookmarks.setCenter(to_geo(m_trans.pro(), m_trans.center()));
}

/** @} */
