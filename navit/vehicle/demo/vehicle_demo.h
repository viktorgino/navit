#pragma once

#include <QObject>
#include <QTimer>

#include "NavitInterfaces.h"
#include <cmath>

extern "C" {
#include "callback.h"
#include "debug.h"
#include "event.h"
#include "util.h"
#include "track.h"
#include "map.h"
#include "route.h"
#include "transform.h"
}

class VehicleDemoFactory : public QObject, public NavitVehicleFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitVehicleFactory_iid FILE "test.json")
    Q_INTERFACES(NavitVehicleFactory)

   public:
    NavitVehiclePlugin *instantiate(NavitInterface *navit) override;
};

class VehicleDemo : public QObject, public NavitVehiclePlugin {
    Q_OBJECT
   public:
    explicit VehicleDemo(NavitInterface *navit, QObject *parent = nullptr);
    ~VehicleDemo();

    int position_attr_get(enum attr_type type, struct attr *attr) override;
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
    void nmea_chksum(char *nmea);
    int m_interval = 1000;
    int m_position_set = 0;
    struct route *m_route = nullptr;
    struct coord_geo m_geo{};
    struct coord m_last{};
    double m_config_speed = 40;
    double m_speed = 0;
    double m_direction = 0;
    QTimer *m_qtimer = nullptr;
    char *m_timep = nullptr;
    char *m_nmea = nullptr;
    bool m_valid = false; /**< Whether the vehicle has valid position data **/
    double m_height = -10;
    QString m_currentIso;
};
