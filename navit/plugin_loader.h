#ifndef NAVIT_PLUGIN_LOADER_H
#define NAVIT_PLUGIN_LOADER_H

#include <QObject>
#include "NavitInterfaces.h"
#include <memory>
#include <vector>

#include "config_loader.h"
#include "core/logging.h"
#include "core/map_set.h"
#include "core/navigation.h"
#include "core/router.h"
#include "core/speech.h"
#include "core/tracking.h"
#ifdef NAVIT_ENABLE_TRAFFIC
#include "core/traffic.h"
#endif
#include "vehicle.h"

extern "C" {
#include "debug.h"
#include "mapset.h"
#include "map.h"
}

class PluginLoader : public QObject {
    Q_OBJECT
   public:
    PluginLoader(NavitConfig &navitConfig, NavitInterface &navit, QObject *parent = nullptr);

    /** Get what should be logged, without the entries that change something else */
    static QList<NavitLogging::Level> debugLevels(const std::vector<NavitDebugConfig> &debugConfigs);

    void loadModules();

    Tracking *getTracking();
    Router *getRoute();
    Navigation *getNavigation();
    SpeechService *getSpeech();
#ifdef NAVIT_ENABLE_TRAFFIC
    TrafficService *getTraffic();
#endif
    Vehicle *getVehicle();
    mapset *getMapset();

    const std::vector<MapSetPtr> &getMapsets() const;

    /** Get the vehicles that are enabled, only one of them exists. They belong to the configuration. */
    QList<const NavitVehicleConfig *> vehicleConfigs() const;
    /** Get the plugin for a vehicle, writes a warning and returns `nullptr` if there is none */
    static NavitVehicleFactory *findVehicle(const NavitVehicleConfig &config);
    /** Replace the vehicle, has to be called from the core thread as soon as it is running */
    void setVehicle(const NavitVehicleConfig &config, NavitVehicleFactory &factory);
    void destroyVehicle();

   private:
    NavitConfig &m_navitConfig;
    NavitInterface &m_navit;

    /* The order matters, because the last one is destroyed first: the vehicle has to close its connection before
     * anything that it reports to is gone, and everything that reads the maps has to be gone before they are closed. */
    std::unique_ptr<SpeechService> m_current_speech;
    std::vector<MapSetPtr> m_mapsets;
    mapset *m_current_mapset = nullptr; /**< One of m_mapsets */
    std::unique_ptr<Tracking> m_current_tracking;
    std::unique_ptr<Router> m_current_route;
    std::unique_ptr<Navigation> m_current_navigation;
#ifdef NAVIT_ENABLE_TRAFFIC
    std::unique_ptr<TrafficService> m_current_traffic; /**< Uses the route, so it has to be destroyed first */
#endif
    std::unique_ptr<Vehicle> m_vehicle; /**< `nullptr` if none is active */

    void loadDebug(const std::vector<NavitDebugConfig> &debugConfigs);
    void loadPlugins(const std::vector<NavitPluginConfig> &plugins);
    void loadVehicle();
    void loadTracking(NavitTrackingConfig &tracking);
    void loadRoute(NavitRouteConfig &route);
    void loadNavigation(NavitNavigationConfig &navigation);
    void loadSpeech(NavitSpeechConfig &speech);
    void loadTraffic(const std::vector<NavitTrafficConfig> &configs);
    void loadMapsets(const std::vector<NavitMapset> &mapsets);
};

#endif