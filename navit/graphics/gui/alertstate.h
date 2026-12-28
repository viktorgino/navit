#pragma once

#include <memory>
#include <optional>

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QString>
#include <QtQml/qqmlregistration.h>

#include "core/core_thread.h"
#include "core/driver_alerts.h"
#include "navitcontroller.h"

/** @brief Looks for the alert at each position. Belongs to the core thread, like NavigationReader. */
class AlertReader : public QObject {
    Q_OBJECT

   public:
    /** What the interface needs to know */
    struct Reading {
        std::optional<DriverAlert> alert;
        Point2i vehicle{}; /**< In projection_mg, only with an alert */
        bool imperial = false;
        bool hasPosition = false; /**< See NavitVehicleState::valid */
        int country = 0;          /**< See NavitVehicleState::country */

        bool operator==(const Reading &) const = default;
    };

    explicit AlertReader(NavitInterface &navit);
    void read();

   signals:
    /** Only if it is another one */
    void alertRead(const AlertReader::Reading &reading);

   private:
    NavitInterface &m_navit;
    std::optional<Reading> m_last;
};

/** @brief What the driver should know now, and what he wants to know at all, for QML. See DriverAlerts. */
class AlertState : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)

    /** Whether there is a place that the driver should know about */
    Q_PROPERTY(bool active READ isActive NOTIFY changed)
    /** The name of the image: "crossing", "crossing-open", "bend-left", "bend-right", "camera" or "school" */
    Q_PROPERTY(QString image READ image NOTIFY changed)
    /** Like "300 m". Empty in a school zone. */
    Q_PROPERTY(QString distance READ distance NOTIFY changed)
    /** In projection_mg */
    Q_PROPERTY(QPoint coordinate READ coordinate NOTIFY changed)
    /** Where the vehicle is, in projection_mg */
    Q_PROPERTY(QPoint vehicle READ vehicle NOTIFY changed)
    /** Of a camera in the unit of the user, 0 if it isn't known */
    Q_PROPERTY(int limit READ limit NOTIFY changed)

    /* The settings. They are saved, and come back with settingsChanged(). */
    Q_PROPERTY(bool levelCrossings READ hasLevelCrossings WRITE setLevelCrossings NOTIFY settingsChanged)
    Q_PROPERTY(bool sharpBends READ hasSharpBends WRITE setSharpBends NOTIFY settingsChanged)
    Q_PROPERTY(bool schools READ hasSchools WRITE setSchools NOTIFY settingsChanged)
    Q_PROPERTY(bool speedCameras READ hasSpeedCameras WRITE setSpeedCameras NOTIFY settingsChanged)
    Q_PROPERTY(bool voice READ hasVoice WRITE setVoice NOTIFY settingsChanged)
    /** Why there are no warnings of cameras where the vehicle is, whatever the setting is. Empty if they are allowed.
     */
    Q_PROPERTY(QString cameraNotice READ cameraNotice NOTIFY countryChanged)

   public:
    using QObject::QObject;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);

    bool isActive() const { return m_reading.alert.has_value(); }
    QString image() const;
    QString distance() const;
    QPoint coordinate() const;
    QPoint vehicle() const { return {m_reading.vehicle.x, m_reading.vehicle.y}; }
    int limit() const;
    QString cameraNotice() const;

    bool hasLevelCrossings() const { return m_settings.levelCrossings; }
    bool hasSharpBends() const { return m_settings.sharpBends; }
    bool hasSchools() const { return m_settings.schools; }
    bool hasSpeedCameras() const { return m_settings.speedCameras; }
    bool hasVoice() const { return m_settings.voice; }
    void setLevelCrossings(bool on) { set(&AlertSettings::levelCrossings, on); }
    void setSharpBends(bool on) { set(&AlertSettings::sharpBends, on); }
    void setSchools(bool on) { set(&AlertSettings::schools, on); }
    void setSpeedCameras(bool on) { set(&AlertSettings::speedCameras, on); }
    void setVoice(bool on) { set(&AlertSettings::voice, on); }

   signals:
    void navitChanged();
    void changed();
    void countryChanged();
    void settingsChanged();

   private:
    QPointer<NavitController> m_navit;
    std::unique_ptr<AlertReader, CoreObjectDeleter> m_reader;
    AlertReader::Reading m_reading;
    AlertSettings m_settings;

    void show(const AlertReader::Reading &reading);
    void readSettings();
    void set(bool AlertSettings::*setting, bool on);
};
