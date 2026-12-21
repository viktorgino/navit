#pragma once

#include <QObject>
#include <QPointer>

#include "NavitInterfaces.h"
#include "core/core_thread.h"
#include "core/router.h"
#include "core/tracking.h"
#include <cmath>

extern "C" {
#include "debug.h"
#include "map.h"
#include "transform.h"
}

class VehicleDemoFactory : public QObject, public NavitVehicleFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitVehicleFactory_iid FILE "vehicle_demo.json")
    Q_INTERFACES(NavitVehicleFactory)

   public:
    std::unique_ptr<NavitVehiclePlugin> instantiate(NavitInterface *navit, const NavitVehicleConfig &config) override;
};

class VehicleDemo : public QObject, public NavitVehiclePlugin {
    Q_OBJECT
   public:
    explicit VehicleDemo(NavitInterface *navit, QObject *parent = nullptr);
    ~VehicleDemo();

    int set_attr(struct attr *attr) override;

    bool isPositionValid() override;
    coord_geo getPosition() override;
    QString getIso8601Time() override;
    double getSpeed() override;
    double getDirection() override;
    int getFixType() override;
    int getLag() override;

    void timer();

   signals:
    void positionValidChanged(const bool &isValid);
    void positionChanged(const coord_geo &position);

   private:
    NavitInterface *m_navit = nullptr;

    int set_attr_do(struct attr *attr);
    int m_interval = 1000;
    int m_position_set = 0;
    QPointer<Router> m_router; /**< Not owned */
    struct coord_geo m_geo{};
    struct coord m_last{};
    double m_config_speed = 40;
    double m_speed = 0;
    double m_direction = 0;
    /** On the core thread, because timer() reads the route, which only that thread may use */
    CoreTimer m_timer{[this] { timer(); }};
    bool m_valid = false; /**< Whether the vehicle has valid position data **/
    double m_height = -10;
};
