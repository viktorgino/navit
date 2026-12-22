#pragma once

#include <QtPlugin>

#include "core/map_driver.h"

/** Implemented by the plugins that read maps, see PluginRegistry */
class NavitMapFactory {
   public:
    virtual ~NavitMapFactory() = default;
    /** Open a map. The libraries of plugins are never unloaded, so the map can exist longer than the factory. */
    virtual MapOpenResult open(const MapOptions &options) = 0;
};
#define NavitMapFactory_iid "navit.NavitMapFactory/2"
Q_DECLARE_INTERFACE(NavitMapFactory, NavitMapFactory_iid)
