#include "core/plugin_registry.h"

#include <algorithm>
#include <map>

#include <QJsonArray>
#include <QJsonObject>
#include <QPluginLoader>

#include "NavitMapPlugin.h"
#include "NavitSpeechPlugin.h"
#include "NavitTrafficPlugin.h"
#include "core/logging.h"
#include "plugin.h"
#include "runtime_paths.h"

PluginRegistry &PluginRegistry::instance() {
    static PluginRegistry registry;
    return registry;
}

PluginRegistry::PluginRegistry() {
    for (const QStaticPlugin &plugin : QPluginLoader::staticPlugins())
        add(plugin.metaData(), QStringLiteral("the program"), plugin.instance);
}

bool PluginRegistry::hasPlugin(const QString &name) const {
    return std::ranges::any_of(m_plugins, [&](const Plugin &plugin) { return plugin.name == name; });
}

bool PluginRegistry::add(const QString &path) {
    std::lock_guard lock(m_mutex);
    if (hasPlugin(path)) return true;

    bool found = false;
    for (const QString &file : NavitPaths::findPlugins(path)) {
        /* the library isn't loaded by this */
        const QJsonObject meta_data = QPluginLoader(file).metaData();
        found |= add(meta_data, file, [file]() -> QObject * {
            QPluginLoader loader(file);
            QObject *factory = loader.instance(); /* the library stays loaded when the loader is destroyed */
            if (!factory) qCCritical(lcConfig) << "Can't load the plugin" << file << ":" << loader.errorString();
            return factory;
        });
    }
    return found;
}

bool PluginRegistry::add(const QJsonObject &meta_data, const QString &source, std::function<QObject *()> load) {
    const QJsonObject description = meta_data["MetaData"].toObject();
    Plugin plugin{.name = description["name"].toString(), .iid = meta_data["IID"].toString().toLatin1()};
    /* also called for the plugins of Qt, and for all libraries that match a pattern */
    if (!plugin.iid.startsWith("navit.") || plugin.name.isEmpty()) return false;
    if (hasPlugin(plugin.name)) return true;

    for (const QJsonValue &type : description["provides"].toArray()) plugin.types.append(type.toString());
    plugin.load = std::move(load);
    qCDebug(lcConfig) << "Found the plugin" << plugin.name << "for" << plugin.types << "in" << source;
    m_plugins.push_back(std::move(plugin));
    return true;
}

QObject *PluginRegistry::find(const char *iid, const QString &type) {
    std::lock_guard lock(m_mutex);
    for (Plugin &plugin : m_plugins) {
        if (plugin.iid != iid || !plugin.types.contains(type, Qt::CaseInsensitive)) continue;
        if (!plugin.factory && !plugin.failed) {
            plugin.factory = plugin.load();
            plugin.failed = !plugin.factory;
            if (plugin.factory) qCDebug(lcConfig) << "Loaded the plugin" << plugin.name;
        }
        if (plugin.factory) return plugin.factory;
    }
    return nullptr;
}

QStringList PluginRegistry::types(const char *iid) const {
    std::lock_guard lock(m_mutex);
    QStringList ret;
    for (const Plugin &plugin : m_plugins) {
        if (plugin.iid == iid) ret += plugin.types;
    }
    return ret;
}

/* Interface for C, see plugin.h */

/** The maps that are created by the core, like the one of the route */
static std::map<QByteArray, map_type_function> &core_map_types() {
    static std::map<QByteArray, map_type_function> types;
    return types;
}

void map_type_register(const char *type, map_type_function function) { core_map_types()[type] = function; }

struct map_priv *map_type_new(
    const char *type, struct map_methods *meth, struct attr **attrs, struct callback_list *cbl) {
    const auto it = core_map_types().find(type);
    if (it != core_map_types().end()) return it->second(meth, attrs, cbl);
    if (auto *factory = PluginRegistry::instance().find<NavitMapFactory>(QString::fromUtf8(type)))
        return factory->create(meth, attrs, cbl);
    qCCritical(lcMap) << "There is no plugin for maps of the type" << type;
    return nullptr;
}

struct speech_priv *speech_type_new(
    const char *type, struct speech_methods *meth, struct attr **attrs, struct attr *parent) {
    if (auto *factory = PluginRegistry::instance().find<NavitSpeechFactory>(QString::fromUtf8(type)))
        return factory->create(meth, attrs, parent);
    qCCritical(lcConfig) << "There is no plugin for speech output with" << type;
    return nullptr;
}

struct traffic_priv *traffic_type_new(
    const char *type, NavitHandle navit, struct traffic_methods *meth, struct attr **attrs, struct callback_list *cbl) {
    if (auto *factory = PluginRegistry::instance().find<NavitTrafficFactory>(QString::fromUtf8(type)))
        return factory->create(navit, meth, attrs, cbl);
    qCCritical(lcTraffic) << "There is no plugin for traffic information from" << type;
    return nullptr;
}
