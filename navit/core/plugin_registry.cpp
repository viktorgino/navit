#include "core/plugin_registry.h"

#include <algorithm>

#include <QJsonArray>
#include <QJsonObject>
#include <QPluginLoader>

#include "NavitMapPlugin.h"
#include "NavitSpeechPlugin.h"
#include "core/logging.h"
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
