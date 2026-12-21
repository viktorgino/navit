#include "plugin_loader.h"

#include "core/logging.h"
#include "core/plugin_registry.h"
#include <QStandardPaths>
#include <algorithm>

extern "C" {
#include "navit_object.h"
}

PluginLoader::PluginLoader(NavitConfig &navitConfig, NavitInterface *navit, QObject *parent)
    : QObject(parent), m_navitConfig(navitConfig), m_navit(navit) {
    assert(m_navit);
    loadDebug(m_navitConfig.debug);
    loadPlugins(m_navitConfig.plugins);
}

PluginLoader::~PluginLoader() {
    destroyVehicle();
    /* everything that reads the maps has to be gone before they are closed */
#ifdef NAVIT_ENABLE_TRAFFIC
    m_current_traffic.reset();
#endif
    m_current_navigation.reset();
    m_current_route.reset();
    delete m_current_tracking;
    for (mapset *ms : std::as_const(m_mapsets)) navit_object_unref(reinterpret_cast<navit_object *>(ms));
}

void PluginLoader::loadModules() {
    loadVehicle();
    loadTracking(m_navitConfig.tracking);
    loadRoute(m_navitConfig.route);
    loadNavigation(m_navitConfig.navigation);
    loadSpeech(m_navitConfig.speech);
    loadTraffic(m_navitConfig.traffic);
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

void PluginLoader::loadPlugins(const QVector<NavitPluginConfig *> &plugins) {
    for (const NavitPluginConfig *plugin : plugins) {
        if (!plugin || !plugin->active) continue;
        if (!PluginRegistry::instance().add(plugin->path)) qCInfo(lcConfig) << "There is no plugin" << plugin->path;
    }
}

QList<NavitVehicleConfig *> PluginLoader::vehicleConfigs() const {
    QList<NavitVehicleConfig *> ret;
    for (NavitVehicleConfig *config : std::as_const(m_navitConfig.vehicle)) {
        if (config && config->enabled) ret.append(config);
    }
    return ret;
}

void PluginLoader::loadVehicle() {
    NavitVehicleConfig *active = nullptr;
    for (NavitVehicleConfig *config : vehicleConfigs()) {
        if (config->active) active = config;
    }
    if (!active)
        qCWarning(lcConfig) << "No active vehicle found!";
    else if (NavitVehicleFactory *factory = findVehicle(*active))
        setVehicle(*active, *factory);
}

NavitVehicleFactory *PluginLoader::findVehicle(const NavitVehicleConfig &config) {
    auto *factory = PluginRegistry::instance().find<NavitVehicleFactory>(config.source.section(':', 0, 0));
    if (!factory) {
        qCWarning(lcConfig) << "There is no plugin for the source" << config.source << "of the vehicle" << config.name
                            << ", available are" << PluginRegistry::instance().types<NavitVehicleFactory>();
    }
    return factory;
}

void PluginLoader::setVehicle(NavitVehicleConfig &config, NavitVehicleFactory &factory) {
    /* the previous one has to close its connection first, both could use the same device */
    m_vehicle.reset();
    m_vehicle = std::make_unique<Vehicle>(m_navit, &config, &factory);
}

void PluginLoader::loadTracking(NavitTrackingConfig &tracking) {
    TrackingConfig cfg;
    cfg.cdfHistSize = tracking.cdf_histsize;
    m_current_tracking = new Tracking(cfg, this);
}

void PluginLoader::loadRoute(NavitRouteConfig &route) {
    m_current_route = std::make_unique<Router>(route.destination_distance > 0 ? route.destination_distance : 50);
}

void PluginLoader::loadNavigation(NavitNavigationConfig &navigation) {
    m_current_navigation = std::make_unique<Navigation>();
    m_current_navigation->loadConfig(navigation);
    if (m_current_route) m_current_navigation->setRouter(m_current_route.get());
}

void PluginLoader::loadSpeech(NavitSpeechConfig &speech) {
    m_current_speech = std::make_unique<SpeechService>();
    m_current_speech->configure(speech);
    if (m_current_navigation) {
        connect(
            m_current_navigation.get(), &Navigation::announceRequested, m_current_speech.get(), &SpeechService::speak);
    }
}

void PluginLoader::loadTraffic(const QVector<NavitTrafficConfig *> &configs) {
#ifdef NAVIT_ENABLE_TRAFFIC
    m_current_traffic = std::make_unique<TrafficService>(m_current_route.get());
    for (const NavitTrafficConfig *config : configs) {
        if (!config || !config->enabled) continue;
        auto *factory = PluginRegistry::instance().find<NavitTrafficFactory>(config->type);
        if (!factory) {
            qCWarning(lcTraffic) << "There is no plugin for traffic information from" << config->type
                                 << ", available are" << PluginRegistry::instance().types<NavitTrafficFactory>();
            continue;
        }
        std::unique_ptr<NavitTrafficProvider> provider = factory->create(config->data);
        if (provider)
            m_current_traffic->addProvider(std::move(provider));
        else
            qCWarning(lcTraffic) << "Can't get traffic information from" << config->type << config->data;
    }
#else
    if (std::ranges::any_of(configs, [](const NavitTrafficConfig *config) { return config && config->enabled; }))
        qCWarning(lcTraffic) << "Traffic information isn't used, Navit was built without NAVIT_ENABLE_TRAFFIC";
#endif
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
            if (map_attr.u.map) {
                mapset_add_attr(ms, &map_attr);
                navit_object_unref(reinterpret_cast<navit_object *>(map_attr.u.map)); /* it belongs to the mapset */
            }
        }
        m_mapsets.append(ms);
        m_current_mapset = ms;
    }
}

Tracking *PluginLoader::getTracking() { return m_current_tracking; }

Router *PluginLoader::getRoute() { return m_current_route.get(); }

Navigation *PluginLoader::getNavigation() { return m_current_navigation.get(); }

SpeechService *PluginLoader::getSpeech() { return m_current_speech.get(); }

#ifdef NAVIT_ENABLE_TRAFFIC
TrafficService *PluginLoader::getTraffic() { return m_current_traffic.get(); }
#endif

Vehicle *PluginLoader::getVehicle() { return m_vehicle.get(); }

QVector<mapset *> &PluginLoader::getMapsets() { return m_mapsets; }

mapset *PluginLoader::getMapset() { return m_current_mapset; }

void PluginLoader::destroyVehicle() { m_vehicle.reset(); }
