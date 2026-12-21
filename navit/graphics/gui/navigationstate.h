#ifndef NAVIGATIONSTATE_H
#define NAVIGATIONSTATE_H

#include <memory>

#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

#include "core/core_thread.h"
#include "core/navigation.h"
#include "navitcontroller.h"

/** @brief Destroys an object that belongs to the core thread. That thread may be using it. */
struct CoreObjectDeleter {
    void operator()(QObject *object) const {
        CoreThread::run([object] { delete object; });
    }
};

/** @brief What NavigationState shows. It doesn't point to anything of the core. */
struct NavigationSnapshot {
    NavigationStatus status = NavigationStatus::Invalid;
    QStringList directions;
    QString nextTurn, nextTurnDistance;
    QUrl nextTurnIcon;
    int distance = -1; /**< To the destination in meters, negative if there is no route */
    int seconds = -1;  /**< Remaining time, negative if there is no route */
    bool imperial = false;
    QString street;
    int speed = 0;
    int speedLimit = -1;
};

/**
 * @brief Reads the state each time something changes
 *
 * Belongs to the core thread, which changes the route, the navigation and the tracking. The user interface never has to
 * wait for it this way.
 */
class NavigationReader : public QObject {
    Q_OBJECT

   public:
    explicit NavigationReader(NavitInterface &navit);
    void read();

   signals:
    void snapshotRead(const NavigationSnapshot &snapshot);

   private:
    NavitInterface &m_navit;
};

/** @brief Where the vehicle is and what the driver has to do next, for QML */
class NavigationState : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(Status status READ status NOTIFY statusChanged)
    /** All instructions up to the destination */
    Q_PROPERTY(QStringList directions READ directions NOTIFY directionsChanged)
    Q_PROPERTY(QString nextTurn READ nextTurn NOTIFY nextTurnChanged)
    Q_PROPERTY(QString nextTurnDistance READ nextTurnDistance NOTIFY nextTurnChanged)
    Q_PROPERTY(QUrl nextTurnIcon READ nextTurnIcon NOTIFY nextTurnChanged)
    /* These are empty if there is no route */
    Q_PROPERTY(QString distance READ distance NOTIFY progressChanged)
    Q_PROPERTY(QString timeLeft READ timeLeft NOTIFY progressChanged)
    Q_PROPERTY(QString arrivalTime READ arrivalTime NOTIFY progressChanged)
    Q_PROPERTY(QString currentStreet READ currentStreet NOTIFY vehicleChanged)
    /** In km/h */
    Q_PROPERTY(int speed READ speed NOTIFY vehicleChanged)
    /** In km/h, negative if it isn't known */
    Q_PROPERTY(int speedLimit READ speedLimit NOTIFY vehicleChanged)

   public:
    enum Status {
        Invalid = static_cast<int>(NavigationStatus::Invalid),
        NoRoute = static_cast<int>(NavigationStatus::NoRoute),
        Idle = static_cast<int>(NavigationStatus::NoDestination),
        WaitingForPosition = static_cast<int>(NavigationStatus::PositionWait),
        Calculating = static_cast<int>(NavigationStatus::Calculating),
        Recalculating = static_cast<int>(NavigationStatus::Recalculating),
        Navigating = static_cast<int>(NavigationStatus::Routing)
    };
    Q_ENUM(Status)

    using QObject::QObject;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);

    Status status() const { return static_cast<Status>(m_state.status); }
    QStringList directions() const { return m_state.directions; }
    QString nextTurn() const { return m_state.nextTurn; }
    QString nextTurnDistance() const { return m_state.nextTurnDistance; }
    QUrl nextTurnIcon() const { return m_state.nextTurnIcon; }
    QString distance() const;
    QString timeLeft() const { return m_state.seconds < 0 ? QString() : formatDuration(m_state.seconds); }
    QString arrivalTime() const;
    QString currentStreet() const { return m_state.street; }
    int speed() const { return m_state.speed; }
    int speedLimit() const { return m_state.speedLimit; }

    static QString formatDuration(int seconds);

   signals:
    void navitChanged();
    void statusChanged();
    void directionsChanged();
    void nextTurnChanged();
    void progressChanged();
    void vehicleChanged();

   private:
    QPointer<NavitController> m_navit;
    std::unique_ptr<NavigationReader, CoreObjectDeleter> m_reader;
    NavigationSnapshot m_state;

    void show(const NavigationSnapshot &snapshot);
};

#endif  // NAVIGATIONSTATE_H
