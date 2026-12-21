#ifndef NAVIT_PLUGIN_LOADER_H
#define NAVIT_PLUGIN_LOADER_H

#include <QObject>
#include "NavitInterfaces.h"
#include <memory>

#include "config_loader.h"
#include "core/logging.h"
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
    PluginLoader(NavitConfig &navitConfig, NavitInterface *navit, QObject *parent = nullptr);
    ~PluginLoader() override;

    /** Get what should be logged, without the entries that change something else */
    static QList<NavitLogging::Level> debugLevels(const QVector<NavitDebugConfig *> &debugConfigs);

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

    QVector<mapset *> &getMapsets();
    QVector<Vehicle *> &getVehicles();

    void setVehicle(Vehicle *vehicle);
    void destroyVehicles();

   private:
    NavitConfig &m_navitConfig;
    NavitInterface *m_navit;

    QVector<mapset *> m_mapsets;

    QVector<Vehicle *> m_vehicles;

    Vehicle *m_current_vehicle = nullptr;
    Tracking *m_current_tracking = nullptr;
    std::unique_ptr<Router> m_current_route;
#ifdef NAVIT_ENABLE_TRAFFIC
    std::unique_ptr<TrafficService> m_current_traffic; /**< Uses the route, so it has to be destroyed first */
#endif
    std::unique_ptr<Navigation> m_current_navigation;
    std::unique_ptr<SpeechService> m_current_speech;
    mapset *m_current_mapset = nullptr;

    void loadDebug(const QVector<NavitDebugConfig *> &debugConfigs);
    void loadPlugins(const QVector<NavitPluginConfig *> &plugins);
    void loadVehicles(QVector<NavitVehicleConfig *> &configs);
    void loadTracking(NavitTrackingConfig &tracking);
    void loadRoute(NavitRouteConfig &route);
    void loadNavigation(NavitNavigationConfig &navigation);
    void loadSpeech(NavitSpeechConfig &speech);
    void loadTraffic(const QVector<NavitTrafficConfig *> &configs);
    void loadMapsets(QVector<NavitMapset *> &mapsets);
};

#endif