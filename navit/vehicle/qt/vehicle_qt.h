#pragma once

#include <QGeoPositionInfoSource>
#include <QGeoSatelliteInfoSource>

#include "NavitInterfaces.h"
#include "core/position_vehicle.h"

class VehicleQtFactory : public QObject, public NavitVehicleFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitVehicleFactory_iid FILE "vehicle_qt.json")
    Q_INTERFACES(NavitVehicleFactory)

   public:
    std::unique_ptr<NavitVehiclePlugin> instantiate(NavitInterface *navit, const NavitVehicleConfig &config) override;
};

/**
 * @brief Gets positions from Qt Positioning
 *
 * Belongs to the main thread, because some of the systems need its event loop. It ends with the program at the latest.
 */
class QtPositionSource : public QObject {
    Q_OBJECT
   public:
    /** @param source Name of a plugin of Qt Positioning, with its parameters. Empty for the one Qt prefers. */
    QtPositionSource(QString source) : m_name(std::move(source)) {}

    void open();

   signals:
    void positionUpdated(const QGeoPositionInfo &info);
    void satellitesVisible(int count);
    void satellitesUsed(int count);
    void failed(const QString &reason);

   private:
    const QString m_name;
    QGeoPositionInfoSource *m_positions = nullptr;
    QGeoSatelliteInfoSource *m_satellites = nullptr;
};

/**
 * @brief Positions from the operating system
 *
 * The source is
 *
 *     qt:                          what Qt prefers: GeoClue, the Windows Location API, ...
 *     qt:<name>[?key=value&...]    a plugin of Qt Positioning and its parameters, for example
 *                                  qt:nmea?nmea.source=serial:/dev/ttyUSB0
 */
class VehicleQt : public PositionVehicle {
    Q_OBJECT
   public:
    explicit VehicleQt(const NavitVehicleConfig &config);
    ~VehicleQt() override;

   protected:
    void open() override;

   private:
    const QString m_name;
    QtPositionSource *m_source = nullptr;
    PositionRecord m_record{.fix = {.hasDirection = false}}; /**< What is known now */

    void close();
    void update(const QGeoPositionInfo &info);
};
