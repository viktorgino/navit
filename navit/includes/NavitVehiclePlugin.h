#pragma once

#include <memory>

#include <QObject>

#include "NavitInterface.h"
#include "core/position.h"

#include "coord.h"

struct NavitVehicleConfig;

/** Everything is called from the core thread, which also has to emit the signals */
class NavitVehiclePlugin {
   public:
    virtual ~NavitVehiclePlugin() = default;
    virtual bool isPositionValid() = 0;
    virtual coord_geo getPosition() = 0;
    virtual QString getIso8601Time() = 0;
    virtual double getSpeed() = 0;
    virtual double getDirection() = 0;
    /** `false` if nobody knows it, see VehicleFix::hasDirection */
    virtual bool hasDirection() { return true; }
    virtual int getFixType() = 0;
    virtual int getLag() = 0;
    /** What else is known about the position, if anything */
    virtual PositionDetails getDetails() { return {}; }

    /**
     * @brief Somebody has chosen where the vehicle is
     *
     * Reports the new position if it is accepted.
     *
     * @return `false` if the plugin gets its position from somewhere else, for example from a receiver
     */
    virtual bool placeAt(const coord_geo &) { return false; }

    // Signals
    virtual void positionValidChanged(const bool &isValid) = 0;
    virtual void positionChanged(const coord_geo &position) = 0;
};

/**
 * @brief Implemented by the plugins that provide a position, see PluginRegistry
 *
 * The type of the plugin is the scheme of NavitVehicleConfig::source, for example "gpsd" for "gpsd://localhost".
 */
class NavitVehicleFactory {
   public:
    virtual ~NavitVehicleFactory() = default;
    /** @param config Exists as long as the plugin that is returned */
    virtual std::unique_ptr<NavitVehiclePlugin> instantiate(
        NavitInterface *navit, const NavitVehicleConfig &config) = 0;
};
#define NavitVehicleFactory_iid "navit.NavitVehicleFactory/3"
Q_DECLARE_INTERFACE(NavitVehicleFactory, NavitVehicleFactory_iid)
