#pragma once

#include <memory>

#include <QObject>
#include <QPointer>
#include <QString>
#include <QtQml/qqmlregistration.h>

#include "core/core_thread.h"
#include "core/speed_monitor.h"
#include "navitcontroller.h"

/** @brief Compares each new speed with the limit. Belongs to the core thread, like NavigationReader. */
class SpeedReader : public QObject {
    Q_OBJECT

   public:
    explicit SpeedReader(NavitInterface &navit);
    void read();

   signals:
    void speedRead(const SpeedReading &reading, bool imperial);
    /** The driver should hear the warning */
    void soundNeeded();

   private:
    NavitInterface &m_navit;
    SpeedMonitor m_monitor;
};

/** @brief How fast the vehicle is and may be, for QML */
class SpeedState : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** In the unit of the user */
    Q_PROPERTY(int speed READ speed NOTIFY changed)
    /** `false` in a tunnel, where nobody knows how fast the vehicle is */
    Q_PROPERTY(bool speedKnown READ isSpeedKnown NOTIFY changed)
    /** In the unit of the user, negative if it isn't known */
    Q_PROPERTY(int limit READ limit NOTIFY changed)
    /** Whether the driver has to be warned */
    Q_PROPERTY(bool tooFast READ isTooFast NOTIFY changed)
    /** "km/h" or "mph" */
    Q_PROPERTY(QString unit READ unit NOTIFY changed)

   public:
    explicit SpeedState(QObject *parent = nullptr);
    ~SpeedState() override;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);

    int speed() const { return m_reading.speed; }
    bool isSpeedKnown() const { return m_reading.known; }
    int limit() const { return m_reading.limit; }
    bool isTooFast() const { return m_reading.tooFast; }
    QString unit() const { return m_imperial ? tr("mph") : tr("km/h"); }

   signals:
    void navitChanged();
    void changed();

   private:
    QPointer<NavitController> m_navit;
    std::unique_ptr<SpeedReader, CoreObjectDeleter> m_reader;
    std::unique_ptr<class WarningSound> m_sound; /**< `nullptr` if none is wanted */
    SpeedReading m_reading;
    bool m_imperial = false;

    void show(const SpeedReading &reading, bool imperial);
};
