#ifndef NAVIT_PLUGIN_LOADER_H
#define NAVIT_PLUGIN_LOADER_H

#include <QObject>
#include <QPluginLoader>
#include "NavitInterfaces.h"
#include "config_loader.h"
#include "core/logging.h"
#include "vehicle.h"

extern "C" {
#include "debug.h"
#include "plugin.h"
#include "track.h"
#include "route.h"
#include "navigation.h"
#include "mapset.h"
#include "map.h"
#include "navit_wrapper.h"
}

class PluginLoader : public QObject {
    Q_OBJECT
   public:
    PluginLoader(NavitConfig &navitConfig, NavitInterface *navit, QObject *parent = nullptr);

    /** Get what should be logged, without the entries that change something else */
    static QList<NavitLogging::Level> debugLevels(const QVector<NavitDebugConfig *> &debugConfigs);

    void loadModules();

    tracking *getTracking();
    route *getRoute();
    navigation *getNavigation();
    Vehicle *getVehicle();
    mapset *getMapset();

    QVector<mapset *> &getMapsets();
    QVector<Vehicle *> &getVehicles();

    void setVehicle(Vehicle *vehicle);
    void destroyVehicles();

   private:
    NavitConfig &m_navitConfig;
    NavitInterface *m_navit;

    QVector<plugin *> m_plugins;
    QVector<mapset *> m_mapsets;

    QVector<Vehicle *> m_vehicles;

    Vehicle *m_current_vehicle = nullptr;
    tracking *m_current_tracking = nullptr;
    route *m_current_route = nullptr;
    navigation *m_current_navigation = nullptr;
    mapset *m_current_mapset = nullptr;

    QMap<QString, QString> m_vehiclePlugins;

    QObject *loadPlugin(QString path);

    void loadQtPlugins(const NavitPluginConfig *plugin, const QString &resolvedPattern);

    void loadDebug(const QVector<NavitDebugConfig *> &debugConfigs);
    void loadPlugins(QVector<NavitPluginConfig *> &plugins);
    void loadVehicles(QVector<NavitVehicleConfig *> &configs);
    void loadTracking(NavitTrackingConfig &tracking);
    void loadRoute(NavitRouteConfig &route);
    void loadNavigation(NavitNavigationConfig &navigation);
    void loadMapsets(QVector<NavitMapset *> &mapsets);
};

#endif