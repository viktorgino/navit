#pragma once

#include <memory>
#include <vector>

#include <QIODevice>
#include <QTimer>

#include "NavitInterfaces.h"
#include "core/nmea.h"
#include "core/position_vehicle.h"

class QSocketNotifier;

class VehicleFileFactory : public QObject, public NavitVehicleFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitVehicleFactory_iid FILE "vehicle_file.json")
    Q_INTERFACES(NavitVehicleFactory)

   public:
    std::unique_ptr<NavitVehiclePlugin> instantiate(NavitInterface *navit, const NavitVehicleConfig &config) override;
};

/**
 * @brief Positions from a recorded track (GPX or NMEA), or from something that sends NMEA
 *
 * The source is one of
 *
 *     file:<path>                 a recorded track, or a device with a GPS receiver (not on Windows)
 *     serial:<path>               a device with a GPS receiver (not on Windows)
 *     socket:<host>:<port>[:text] a server, `text` is sent to it after connecting
 *     pipe:<command>              the output of a program
 */
class VehicleFile : public PositionVehicle {
    Q_OBJECT
   public:
    explicit VehicleFile(const NavitVehicleConfig &config);
    ~VehicleFile() override;

   protected:
    void open() override;

   private:
    const QString m_source;
    const bool m_ignoreChecksum;
    const int m_baudrate;
    const int m_interval; /**< Milliseconds between the positions of a track, 0 for what was recorded */
    const bool m_stopAtEnd;

    /* a recorded track */
    std::vector<PositionRecord> m_track;
    std::size_t m_next = 0; /**< in m_track */
    QTimer m_timer{this};

    /* everything else */
    std::unique_ptr<QIODevice> m_device;
    std::unique_ptr<QSocketNotifier> m_notifier; /**< for m_device if it doesn't have signals */
    std::unique_ptr<NmeaParser> m_parser;
    QByteArray m_buffer;    /**< The line that isn't complete yet */
    QTimer m_publish{this}; /**< The position is used when the other sentences for it had time to arrive */

    void openTrack(const QString &path);
    void openDevice(const QString &path);
    void openSocket(const QString &address);
    void openPipe(const QString &command);
    void showNext();
    void read();
    /** Close the device and try again later */
    void lost(const QString &reason);
    void close();
};
