#pragma once

#include <memory>

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include "config_loader_navit.h"
#include "core/core_thread.h"
#include "core/driving_monitor.h"
#include "navitcontroller.h"

/** @brief Looks at the speed of each new position. Belongs to the core thread, like NavigationReader. */
class DrivingReader : public QObject {
    Q_OBJECT

   public:
    DrivingReader(NavitInterface &navit, double speed);
    void read();
    void allowPassenger();

   signals:
    /** Only if it has changed, that isn't often */
    void reducedChanged(bool reduced);

   private:
    NavitInterface &m_navit;
    double m_speed;
    DrivingMonitor m_monitor;
    QTimer m_timer{this}; /**< For what changes without a position */
    bool m_reduced = false;

    /** Another source of the position knows nothing about the last one */
    void startAgain();
    void tell();
};

/**
 * @brief Whether the user interface is reduced because the vehicle is driving, for QML
 *
 * This is the only place that decides it, see DrivingMonitor for the rules. A simulated drive is like a real one.
 */
class DrivingState : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** Only what can be used at a glance is available: no keyboard, no long lists */
    Q_PROPERTY(bool reduced READ isReduced NOTIFY reducedChanged)
    /** Whether a passenger may use everything nevertheless. There must not be a button for it otherwise. */
    Q_PROPERTY(bool passengerOverride READ hasPassengerOverride NOTIFY restrictionsChanged)

   public:
    using QObject::QObject;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    bool isReduced() const { return m_reduced; }
    bool hasPassengerOverride() const { return m_restrictions.passenger_override; }

    /** Use other ones than navit.json has, and forget what is known about the vehicle */
    void setRestrictions(const NavitDrivingRestrictionsConfig &restrictions);

    /** A passenger uses the program, and not the driver. This ends by itself. */
    Q_INVOKABLE void allowPassenger();

   signals:
    void navitChanged();
    void reducedChanged();
    void restrictionsChanged();

   private:
    QPointer<NavitController> m_navit;
    NavitDrivingRestrictionsConfig m_restrictions;
    std::unique_ptr<DrivingReader, CoreObjectDeleter> m_reader; /**< `nullptr` if nothing is ever reduced */
    bool m_reduced = false;

    void setReduced(bool reduced);
};
