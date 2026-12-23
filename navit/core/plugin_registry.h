#pragma once

#include <functional>
#include <mutex>
#include <vector>

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>

class QJsonObject;

/**
 * @brief Knows which plugins are available, and loads them when they are needed
 *
 * A plugin is a Qt plugin that implements one of the factory interfaces NavitGraphicsFactory, NavitMapFactory,
 * NavitRoutingFactory, NavitSpeechFactory, NavitTrafficFactory or NavitVehicleFactory. It is either a library, or part
 * of the program (see the CMake option NAVIT_STATIC_PLUGINS). The JSON file that is given to Q_PLUGIN_METADATA
 * describes it:
 *
 *     { "name": "map_binfile", "provides": ["binfile"] }
 *
 * "provides" lists the types that can be used in the configuration, it isn't case sensitive.
 *
 * Can be used from any thread.
 */
class PluginRegistry {
   public:
    static PluginRegistry &instance();

    /**
     * @brief Add plugins from libraries. They aren't loaded until they are needed.
     *
     * @param path Name of a plugin like "map_binfile", or the path of a library. See NavitPaths::findPlugins()
     * @return false if there is no such plugin
     */
    bool add(const QString &path);

    /**
     * @brief Get the factory of a plugin, load the plugin if necessary
     *
     * @tparam Factory The interface of the factory
     * @param type One of the types provided by the plugin
     * @return The factory, which exists as long as the program runs. `nullptr` if there is none.
     */
    template <class Factory>
    Factory *find(const QString &type) {
        return qobject_cast<Factory *>(find(qobject_interface_iid<Factory *>(), type));
    }

    /** Get the types that are provided by the plugins with an interface */
    template <class Factory>
    QStringList types() const {
        return types(qobject_interface_iid<Factory *>());
    }

   private:
    struct Plugin {
        QString name;
        QByteArray iid;
        QStringList types;
        std::function<QObject *()> load;
        QObject *factory = nullptr;
        bool failed = false;
    };

    mutable std::recursive_mutex m_mutex;
    std::vector<Plugin> m_plugins;

    PluginRegistry();
    bool hasPlugin(const QString &name) const;
    bool add(const QJsonObject &meta_data, const QString &source, std::function<QObject *()> load);
    QObject *find(const char *iid, const QString &type);
    QStringList types(const char *iid) const;
};
