#include "plugin_loader.h"

#include "core/logging.h"
#include "runtime_paths.h"
#include <QFileInfo>
#include <QStandardPaths>

PluginLoader::PluginLoader(NavitConfig &navitConfig, NavitInterface *navit, QObject *parent)
    : QObject(parent), m_navitConfig(navitConfig), m_navit(navit) {
    assert(m_navit);
    loadDebug(m_navitConfig.debug);
    loadPlugins(m_navitConfig.plugins);
}
void PluginLoader::loadModules() {
    loadVehicles(m_navitConfig.vehicle);
    loadTracking(m_navitConfig.tracking);
    loadRoute(m_navitConfig.route);
    loadNavigation(m_navitConfig.navigation);
    loadMapsets(m_navitConfig.mapsets);
}

QList<NavitLogging::Level> PluginLoader::debugLevels(const QVector<NavitDebugConfig *> &debugConfigs) {
    static const QStringList levelNames = {"error", "warning", "info", "debug"};
    QList<NavitLogging::Level> levels;
    for (const NavitDebugConfig *debug : debugConfigs) {
        if (!debug || debug->name.isEmpty()) continue;
        const int level = debug->dbg_level.isEmpty() ? debug->level : levelNames.indexOf(debug->dbg_level.toLower());
        if (debug->name == "segv" || debug->name == "timestamps") continue;
        if (level < lvl_error || level > lvl_debug) {
            qCWarning(lcConfig) << "Unknown debug level:" << debug->dbg_level << debug->level << "for" << debug->name;
        }
        else {
            levels.append({debug->name, static_cast<dbg_level>(level)});
        }
    }
    return levels;
}

void PluginLoader::loadDebug(const QVector<NavitDebugConfig *> &debugConfigs) {
    for (const NavitDebugConfig *debug : debugConfigs) {
        if (!debug) continue;
        if (debug->name == "segv") NavitLogging::setCrashHandler(debug->level > 0);
        if (debug->name == "timestamps") NavitLogging::setTimestamps(debug->level > 0);
    }
    const QList<NavitLogging::Level> levels = debugLevels(debugConfigs);
    if (!levels.isEmpty()) NavitLogging::setLevels(levels);
}

void PluginLoader::loadPlugins(QVector<NavitPluginConfig *> &plugins) {
    for (const NavitPluginConfig *plugin : plugins) {
        if (!plugin || !plugin->active) continue;
        const QString resolvedPattern = NavitPaths::resolvePluginPattern(plugin->path);
        QByteArray pathBytes = resolvedPattern.toLocal8Bit();
        struct plugin *pl = plugin_new(pathBytes.data(), plugin->active, plugin->lazy, plugin->ondemand);
        if (pl && plugin_has_init(pl)) {
            m_plugins.append(pl);
        }
        else {
            loadQtPlugins(plugin, resolvedPattern);
        }
    }
}

void PluginLoader::loadQtPlugins(const NavitPluginConfig *plugin, const QString &resolvedPattern) {
    struct file_wordexp *we;
    int i, count;
    char **array;

    if (!plugin || resolvedPattern.isEmpty()) {
        dbg(lvl_error, "Invalid path_pattern");
        return;
    }

    QByteArray pathBytes = resolvedPattern.toLocal8Bit();
    dbg(lvl_debug, "path=\"%s\", active=%d, lazy=%d, ondemand=%d", pathBytes.constData(), plugin->active, plugin->lazy,
        plugin->ondemand);

    we = file_wordexp_new(pathBytes.constData());
    count = file_wordexp_get_count(we);
    array = file_wordexp_get_array(we);
    dbg(lvl_info, "expanded to %d words", count);
    if (count > 0 && (count != 1 || file_exists(array[0]))) {
        for (i = 0; i < count; i++) {
            QString path = QString::fromLocal8Bit(array[i]);
            QString name = QFileInfo(path).fileName();
            if (name.endsWith(".so"))
                name.chop(3);
            else if (name.endsWith(".dll"))
                name.chop(4);
            else
                continue;

            if (name.startsWith("lib")) name.remove(0, 3);

            QStringList parts = name.split("_");
            if (parts.size() < 2) continue;

            QString category = parts[0];
            QString pluginName = parts.mid(1).join("_").toLower();
            if (category == "vehicle") {
                m_vehiclePlugins[pluginName] = path;
            }
        }
    }
    file_wordexp_destroy(we);
}

QObject *PluginLoader::loadPlugin(QString path) {
    QPluginLoader pluginLoader(path);
    pluginLoader.load();
    if (pluginLoader.isLoaded()) {
        qCDebug(lcConfig) << "loaded module " << path;
    }
    else {
        qCWarning(lcConfig) << "Unable to load plugin: " << path << pluginLoader.errorString();
        return nullptr;
    }
    QObject *plugin = pluginLoader.instance();
    return plugin;
}

void PluginLoader::loadVehicles(QVector<NavitVehicleConfig *> &configs) {
    for (NavitVehicleConfig *config : configs) {
        if (!config) {
            qCWarning(lcConfig) << "Invalid vehicle config!";
            continue;
        }
        if (!config->enabled) continue;

        QString name = config->name.toLower();
        if (!m_vehiclePlugins.contains(name)) {
            qCWarning(lcConfig) << "No plugin for:" << name;
            continue;
        }

        const QString pluginPath = m_vehiclePlugins.value(name);
        NavitVehicleFactory *factory = qobject_cast<NavitVehicleFactory *>(loadPlugin(pluginPath));
        if (!factory) {
            qCWarning(lcConfig) << "Unable to load vehicle factory for:" << config->name << pluginPath;
            continue;
        }
        Vehicle *vehicle = new Vehicle(m_navit, config, factory, this);

        m_vehicles.append(vehicle);

        if (config->active) {
            m_current_vehicle = vehicle;
        }
    }

    if (!m_current_vehicle) {
        qCWarning(lcConfig) << "No active vehicle found!";
    }
}

void PluginLoader::loadTracking(NavitTrackingConfig &tracking) {
    struct attr track_attr{};
    track_attr.type = attr_cdf_histsize;
    track_attr.u.num = tracking.cdf_histsize;
    struct attr *attrs[] = {&track_attr, nullptr};
    m_current_tracking = tracking_new(NULL, attrs);
}

void PluginLoader::loadRoute(NavitRouteConfig &route) {
    struct attr route_attr{};
    route_attr.type = attr_destination_distance;
    route_attr.u.num = route.destination_distance;
    struct attr *attrs[] = {&route_attr, nullptr};
    m_current_route = route_new(NULL, attrs);
}

void PluginLoader::loadNavigation(NavitNavigationConfig &navigation) {
    struct attr parent{};
    parent.type = attr_navit;
    parent.u.navit = m_navit;

    struct attr *attrs[] = {nullptr};
    m_current_navigation = navigation_new(&parent, attrs);
    if (!m_current_navigation) return;

    for (const NavitAnnounceConfig *announce : navigation.announce) {
        if (!announce) continue;
        for (const QString &type : announce->type.split(",")) {
            QByteArray typeBytes = type.trimmed().toLocal8Bit();
            item_type itemType = item_from_name(typeBytes.constData());
            int level[] = {
                announce->level0,
                announce->level1,
                announce->level2,
            };

            if (itemType != type_none) {
                navigation_set_announce(m_current_navigation, itemType, level);
            }
            else {
                qCWarning(lcConfig) << "Invalid type for announcement:" << type;
            }
        }
    }
}

void PluginLoader::loadMapsets(QVector<NavitMapset *> &mapsets) {
    for (NavitMapset *mapset : mapsets) {
        if (!mapset) continue;

        struct attr *empty_attrs[] = {nullptr};
        struct mapset *ms = mapset_new(NULL, empty_attrs);
        if (!ms) continue;

        for (const NavitMap *map : mapset->getMaps()) {
            if (!map || !map->enabled) continue;

            QString resolvedData = map->data;
            if (resolvedData.contains("$NAVIT_USER_DATADIR")) {
                QString dataDir = qEnvironmentVariable("NAVIT_USER_DATADIR");
                if (dataDir.isEmpty()) dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
                resolvedData.replace("$NAVIT_USER_DATADIR", dataDir);
            }

            if (map->type.isEmpty() || resolvedData.isEmpty()) {
                qCWarning(lcConfig) << "Skipping map with empty type or data path";
                continue;
            }

            QByteArray typeBytes = map->type.toLocal8Bit();
            QByteArray dataBytes = resolvedData.toLocal8Bit();

            struct attr map_attr{};
            struct attr type_at{};
            struct attr data_at{};
            type_at.type = attr_type;
            type_at.u.str = typeBytes.data();
            data_at.type = attr_data;
            data_at.u.str = dataBytes.data();

            struct attr *map_attrs[] = {&type_at, &data_at, nullptr};

            map_attr.type = attr_map;
            map_attr.u.map = map_new(NULL, map_attrs);
            if (map_attr.u.map) mapset_add_attr(ms, &map_attr);
        }
        m_mapsets.append(ms);
        m_current_mapset = ms;
    }
}

tracking *PluginLoader::getTracking() { return m_current_tracking; }

route *PluginLoader::getRoute() { return m_current_route; }

navigation *PluginLoader::getNavigation() { return m_current_navigation; }

Vehicle *PluginLoader::getVehicle() { return m_current_vehicle; }

QVector<mapset *> &PluginLoader::getMapsets() { return m_mapsets; }

mapset *PluginLoader::getMapset() { return m_current_mapset; }

QVector<Vehicle *> &PluginLoader::getVehicles() { return m_vehicles; }

void PluginLoader::destroyVehicles() {
    m_current_vehicle = nullptr;
    qDeleteAll(m_vehicles);
    m_vehicles.clear();
}
void PluginLoader::setVehicle(Vehicle *vehicle) { m_current_vehicle = vehicle; }
