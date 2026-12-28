#include "plugin_loader.h"

#include "core/cached_file.h"
#include "core/logging.h"
#include "core/map_settings.h"
#include "core/plugin_registry.h"
#include <QStandardPaths>
#include <algorithm>
#include <utility>

PluginLoader::PluginLoader(NavitConfig &navitConfig, NavitInterface &navit, QObject *parent)
    : QObject(parent), m_navitConfig(navitConfig), m_navit(navit) {
    loadDebug(m_navitConfig.debug);
    loadPlugins(m_navitConfig.plugins);
}

void PluginLoader::loadModules() {
    loadVehicle();
    loadTracking(m_navitConfig.tracking);
    loadRoute(m_navitConfig.route);
    loadNavigation(m_navitConfig.navigation);
    loadSpeech(m_navitConfig.speech);
    loadTraffic(m_navitConfig.traffic);
    FileCache::instance()->setCapacity(static_cast<std::size_t>(m_navitConfig.getPerformance().map_cache_mb) << 20);
    setMaps(mapSources().open());
}

QList<NavitLogging::Level> PluginLoader::debugLevels(const std::vector<NavitDebugConfig> &debugConfigs) {
    static const QStringList levelNames = {"error", "warning", "info", "debug"};
    QList<NavitLogging::Level> levels;
    for (const NavitDebugConfig &debug : debugConfigs) {
        if (debug.name.isEmpty()) continue;
        const int level = debug.dbg_level.isEmpty() ? debug.level : levelNames.indexOf(debug.dbg_level.toLower());
        if (debug.name == "segv" || debug.name == "timestamps") continue;
        if (level < lvl_error || level > lvl_debug) {
            qCWarning(lcConfig) << "Unknown debug level:" << debug.dbg_level << debug.level << "for" << debug.name;
        }
        else {
            levels.append({debug.name, static_cast<dbg_level>(level)});
        }
    }
    return levels;
}

void PluginLoader::loadDebug(const std::vector<NavitDebugConfig> &debugConfigs) {
    for (const NavitDebugConfig &debug : debugConfigs) {
        if (debug.name == "segv") NavitLogging::setCrashHandler(debug.level > 0);
        if (debug.name == "timestamps") NavitLogging::setTimestamps(debug.level > 0);
    }
    const QList<NavitLogging::Level> levels = debugLevels(debugConfigs);
    if (!levels.isEmpty()) NavitLogging::setLevels(levels);
}

void PluginLoader::loadPlugins(const std::vector<NavitPluginConfig> &plugins) {
    for (const NavitPluginConfig &plugin : plugins) {
        if (!plugin.active) continue;
        if (!PluginRegistry::instance().add(plugin.path)) qCInfo(lcConfig) << "There is no plugin" << plugin.path;
    }
}

QList<const NavitVehicleConfig *> PluginLoader::vehicleConfigs() const {
    QList<const NavitVehicleConfig *> ret;
    for (const NavitVehicleConfig &config : m_navitConfig.vehicle) {
        if (config.enabled) ret.append(&config);
    }
    return ret;
}

void PluginLoader::loadVehicle() {
    const NavitVehicleConfig *active = nullptr;
    for (const NavitVehicleConfig *config : vehicleConfigs()) {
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

void PluginLoader::setVehicle(const NavitVehicleConfig &config, NavitVehicleFactory &factory) {
    /* the previous one has to close its connection first, both could use the same device */
    m_vehicle.reset();
    m_vehicle = std::make_unique<Vehicle>(m_navit, config, factory);
}

void PluginLoader::loadTracking(NavitTrackingConfig &tracking) {
    TrackingConfig cfg;
    cfg.cdfHistSize = tracking.cdf_histsize;
    cfg.useHistory = tracking.history;
    m_current_tracking = std::make_unique<Tracking>(cfg);
}

void PluginLoader::loadRoute(NavitRouteConfig &route) {
    m_current_route = std::make_unique<Router>(route.destination_distance > 0 ? route.destination_distance : 50);
    m_current_route->setAlternatives(route.getAlternatives());
}

void PluginLoader::loadNavigation(NavitNavigationConfig &navigation) {
    m_current_navigation = std::make_unique<Navigation>();
    m_current_navigation->loadConfig(navigation);
    if (m_current_route) m_current_navigation->setRouter(m_current_route.get());
}

void PluginLoader::loadSpeech(NavitSpeechConfig &speech) {
    m_current_speech = std::make_unique<SpeechService>();
    m_current_speech->configure(speech, m_current_navigation ? m_current_navigation->promptLanguage() : QString());
    if (m_current_navigation) {
        const Navigation *navigation = m_current_navigation.get();
        SpeechService *service = m_current_speech.get();
        connect(navigation, &Navigation::announceRequested, service, &SpeechService::speak);
        connect(navigation, &Navigation::promptsExpected, service, &SpeechService::prepare);
        connect(navigation, &Navigation::placeAhead, service, &SpeechService::setPlaceAhead);
        connect(navigation, &Navigation::promptsOutdated, service, &SpeechService::discard);
    }
}

void PluginLoader::loadTraffic(const std::vector<NavitTrafficConfig> &configs) {
#ifdef NAVIT_ENABLE_TRAFFIC
    m_current_traffic = std::make_unique<TrafficService>(*m_current_route);
    for (const NavitTrafficConfig &config : configs) {
        if (!config.enabled) continue;
        auto *factory = PluginRegistry::instance().find<NavitTrafficFactory>(config.type);
        if (!factory) {
            qCWarning(lcTraffic) << "There is no plugin for traffic information from" << config.type
                                 << ", available are" << PluginRegistry::instance().types<NavitTrafficFactory>();
            continue;
        }
        std::unique_ptr<NavitTrafficProvider> provider = factory->create(config.data);
        if (provider)
            m_current_traffic->addProvider(std::move(provider));
        else
            qCWarning(lcTraffic) << "Can't get traffic information from" << config.type << config.data;
    }
#else
    if (std::ranges::any_of(configs, &NavitTrafficConfig::enabled))
        qCWarning(lcTraffic) << "Traffic information isn't used, Navit was built without NAVIT_ENABLE_TRAFFIC";
#endif
}

MapSources PluginLoader::mapSources() const {
    MapSources ret;
    const std::vector<NavitMapset> &mapsets = m_navitConfig.mapsets;
    for (const NavitMap &map : mapsets.empty() ? std::vector<NavitMap>() : mapsets.back().maps) {
        MapOptions options{.type = map.type, .path = map.data, .is_off = !map.enabled};
        if (options.path.contains("$NAVIT_USER_DATADIR")) {
            QString dataDir = qEnvironmentVariable("NAVIT_USER_DATADIR");
            if (dataDir.isEmpty()) dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
            options.path.replace("$NAVIT_USER_DATADIR", dataDir);
        }
        if (options.type.isEmpty() || options.path.isEmpty()) {
            if (map.enabled) qCWarning(lcConfig) << "Skipping map with empty type or data path";
            continue;
        }
        ret.maps.push_back(std::move(options));
    }
    ret.folder = MapSettings::chosenFolder(m_navitConfig.map_manager.folder);
    return ret;
}

MapCollection PluginLoader::getMaps() const {
    std::lock_guard lock(m_maps_mutex);
    return m_maps;
}

void PluginLoader::setMaps(MapCollection maps) {
    std::lock_guard lock(m_maps_mutex);
    std::swap(m_maps, maps); /* the last ones may be closed by this, without the lock */
}

Tracking *PluginLoader::getTracking() { return m_current_tracking.get(); }

Router *PluginLoader::getRoute() { return m_current_route.get(); }

Navigation *PluginLoader::getNavigation() { return m_current_navigation.get(); }

SpeechService *PluginLoader::getSpeech() { return m_current_speech.get(); }

#ifdef NAVIT_ENABLE_TRAFFIC
TrafficService *PluginLoader::getTraffic() { return m_current_traffic.get(); }
#endif

Vehicle *PluginLoader::getVehicle() { return m_vehicle.get(); }

void PluginLoader::destroyVehicle() { m_vehicle.reset(); }
