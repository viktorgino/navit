#pragma once

#include <memory>

#include <QTcpSocket>

#include "NavitInterfaces.h"
#include "core/position_vehicle.h"

class QJsonObject;

class VehicleGpsdFactory : public QObject, public NavitVehicleFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitVehicleFactory_iid FILE "vehicle_gpsd.json")
    Q_INTERFACES(NavitVehicleFactory)

   public:
    std::unique_ptr<NavitVehiclePlugin> instantiate(NavitInterface *navit, const NavitVehicleConfig &config) override;
};

/**
 * @brief Positions from gpsd
 *
 * The source is gpsd://<host>[:port]. Uses the JSON protocol of gpsd (https://gpsd.io/gpsd_json.html), which is the
 * same for all versions since 3.0. That's why it doesn't need libgps, whose interface depends on the version.
 */
class VehicleGpsd : public PositionVehicle {
    Q_OBJECT
   public:
    explicit VehicleGpsd(const NavitVehicleConfig &config);
    ~VehicleGpsd() override;

   protected:
    void open() override;

   private:
    const QString m_source;
    const bool m_nmea;                                       /**< Also receive the sentences, to record them */
    std::unique_ptr<QTcpSocket> m_socket;                    /**< Another one for each connection */
    QByteArray m_buffer;                                     /**< The line that isn't complete yet */
    PositionRecord m_record{.fix = {.hasDirection = false}}; /**< What is known now */

    void close();
    void read();
    void readReport(const QJsonObject &report);
    void readPosition(const QJsonObject &report);
    void readSatellites(const QJsonObject &report);
};
