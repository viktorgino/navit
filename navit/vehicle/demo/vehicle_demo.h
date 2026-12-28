#pragma once

#include <QObject>
#include <QPointer>

#include "NavitInterfaces.h"
#include "core/core_thread.h"
#include "core/router.h"
#include "core/tracking.h"
#include <cmath>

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

    bool isPositionValid() override;
    coord_geo getPosition() override;
    QString getIso8601Time() override;
    double getSpeed() override;
    double getDirection() override;
    int getFixType() override;
    int getLag() override;
    bool placeAt(const coord_geo &position) override;

    void timer();

   signals:
    void positionValidChanged(const bool &isValid);
    void positionChanged(const coord_geo &position);

   private:
    void setPosition(Point2i position);

    NavitInterface *m_navit = nullptr;

    int m_interval = 1000;
    int m_position_set = 0;
    QPointer<Router> m_router; /**< Not owned */
    struct coord_geo m_geo{};
    Point2i m_last;
    double m_config_speed = 40;
    double m_speed = 0;
    double m_direction = 0;
    /** On the core thread, because timer() reads the route, which only that thread may use */
    CoreTimer m_timer{[this] { timer(); }};
    bool m_valid = false;       /**< Whether the vehicle has valid position data **/
    bool m_underground = false; /**< The position is in a tunnel */
    double m_height = -10;
};
