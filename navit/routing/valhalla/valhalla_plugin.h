#pragma once

#include <QObject>

#include "NavitRoutingPlugin.h"

/** @brief Calculates routes with Valhalla, see README.md */
class ValhallaRoutingPlugin : public QObject, public NavitRoutingFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitRoutingFactory_iid FILE "valhalla_plugin.json")
    Q_INTERFACES(NavitRoutingFactory)

   public:
    std::unique_ptr<NavitRoutingData> open(const RoutingDataOptions &options, QString *error) override;
};
