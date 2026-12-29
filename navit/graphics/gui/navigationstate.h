#pragma once

#include <cstddef>
#include <memory>

#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include "core/core_thread.h"
#include "core/lane_guidance.h"
#include "core/navigation.h"
#include "core/signpost.h"
#include "navitcontroller.h"

/** @brief What NavigationState shows. It doesn't point to anything of the core. */
struct NavigationSnapshot {
    NavigationStatus status = NavigationStatus::Invalid;
    QString nextTurn, nextTurnBesideSign, nextTurnDistance;
    Signpost sign;              /**< At the next maneuver */
    bool isSignLeft = false;    /**< The road that it is for turns off to the left */
    Lanes lanes;                /**< That the driver needs now */
    bool routeHasLanes = false; /**< Some of the junctions have them */
    QString nextTurnIcon;       /**< The file without the end of its name, see NavigationState::setDark() */
    QString thenIcon;           /**< The same for the maneuver that follows at once, empty if there is time */
    int distance = -1;          /**< To the destination in meters, negative if there is no route */
    int seconds = -1;           /**< Remaining time, negative if there is no route */
    bool routeOutdated = false;
    bool routeLost = false;
    QString routeError;
    QString routeNotice;
    QString lineHint;
    bool imperial = false;
    QString street;
    bool estimated = false;   /**< See NavitVehicleState::estimated */
    bool hasPosition = false; /**< See NavitVehicleState::valid */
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

    /**
     * @brief Get the street behind a maneuver, or what to do there if nothing is known about it
     *
     * @param hasSign Without the numbers that are on Maneuver::sign, the driver sees it beside the text
     */
    static QString describe(const Maneuver &maneuver, bool hasSign);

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
    Q_PROPERTY(QString nextTurn READ nextTurn NOTIFY nextTurnChanged)
    /** The same if #sign can be seen, only without what the sign says already */
    Q_PROPERTY(QString nextTurnBesideSign READ nextTurnBesideSign NOTIFY nextTurnChanged)
    Q_PROPERTY(QString nextTurnDistance READ nextTurnDistance NOTIFY nextTurnChanged)
    /** Whether the background of the interface is dark, there is another nextTurnIcon for it */
    Q_PROPERTY(bool dark READ isDark WRITE setDark NOTIFY darkChanged)
    Q_PROPERTY(QUrl nextTurnIcon READ nextTurnIcon NOTIFY nextTurnChanged)
    /** The maneuver after it if there is no time between them, see Navigation::secondManeuver(). Empty otherwise. */
    Q_PROPERTY(QUrl thenIcon READ thenIcon NOTIFY nextTurnChanged)
    /**
     * What is on the signs at the next maneuver. Empty if nothing is known.
     *
     * "exit" is the number of the exit or the junction, "left" whether one leaves there. "places" are names. "roads"
     * are numbers, each one has a "text". The sign and each road have "background" and "foreground" for their colours,
     * a road only if they are known.
     */
    Q_PROPERTY(QVariantMap sign READ sign NOTIFY signChanged)
    /**
     * The lanes from left to right that the driver should see now, empty if there are none
     *
     * Each one has "arrows", for example "through" and "turn-right", and the "used" one, empty if the lane is wrong.
     * "advice" is "recommended", "possible" or "wrong".
     */
    Q_PROPERTY(QVariantList lanes READ lanes NOTIFY lanesChanged)
    /** How many lanes are there on the left and on the right of #lanes, none of them is right */
    Q_PROPERTY(int lanesLeft READ lanesLeft NOTIFY lanesChanged)
    Q_PROPERTY(int lanesRight READ lanesRight NOTIFY lanesChanged)
    /** Whether there are lanes somewhere on the route, so that they need a place */
    Q_PROPERTY(bool routeHasLanes READ routeHasLanes NOTIFY routeHasLanesChanged)
    /* These are empty if there is no route */
    Q_PROPERTY(QString distance READ distance NOTIFY progressChanged)
    Q_PROPERTY(QString timeLeft READ timeLeft NOTIFY progressChanged)
    Q_PROPERTY(QString arrivalTime READ arrivalTime NOTIFY progressChanged)
    /** The same as #timeLeft, negative if there is no route */
    Q_PROPERTY(int secondsLeft READ secondsLeft NOTIFY progressChanged)
    /** The maps were replaced and the new ones have no route, so the last one is still used. The driver should know. */
    Q_PROPERTY(bool routeOutdated READ isRouteOutdated NOTIFY routeOutdatedChanged)
    /** There is no route from where the vehicle is, the last one can only be used again if the driver goes back to it.
     * Then there are also no instructions, and nobody knows when he arrives. */
    Q_PROPERTY(bool routeLost READ isRouteLost NOTIFY routeLostChanged)
    /** Why there is no route, empty if there is nothing special to tell */
    Q_PROPERTY(QString routeError READ routeError NOTIFY routeErrorChanged)
    /** Why there is another route than before, for example because a street ahead will be closed. Empty for others. */
    Q_PROPERTY(QString routeNotice READ routeNotice NOTIFY routeNoticeChanged)
    /** Where the route follows a line because there is no street: that, and how far away the line is. Empty elsewhere.
     */
    Q_PROPERTY(QString lineHint READ lineHint NOTIFY lineHintChanged)
    Q_PROPERTY(QString currentStreet READ currentStreet NOTIFY currentStreetChanged)
    /** The vehicle is in a tunnel without a position, the map and #currentStreet only show where it probably is */
    Q_PROPERTY(bool positionEstimated READ isPositionEstimated NOTIFY positionEstimatedChanged)
    /** `false` as long as nobody knows where the vehicle is */
    Q_PROPERTY(bool positionKnown READ isPositionKnown NOTIFY positionKnownChanged)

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
    bool isDark() const { return m_dark; }
    void setDark(bool dark);

    Status status() const { return static_cast<Status>(m_state.status); }
    QString nextTurn() const { return m_state.nextTurn; }
    QString nextTurnBesideSign() const { return m_state.nextTurnBesideSign; }
    QString nextTurnDistance() const { return m_state.nextTurnDistance; }
    QUrl nextTurnIcon() const { return iconFile(m_state.nextTurnIcon); }
    QUrl thenIcon() const { return iconFile(m_state.thenIcon); }
    QVariantMap sign() const { return describe(m_state.sign, m_state.isSignLeft); }
    QVariantList lanes() const { return describe(m_state.lanes, m_visibleLanes); }
    int lanesLeft() const { return static_cast<int>(m_visibleLanes.first); }
    int lanesRight() const;
    bool routeHasLanes() const { return m_state.routeHasLanes; }
    QString distance() const;
    QString timeLeft() const { return m_state.seconds < 0 ? QString() : formatDuration(m_state.seconds); }
    QString arrivalTime() const;
    int secondsLeft() const { return m_state.seconds; }
    bool isRouteOutdated() const { return m_state.routeOutdated; }
    bool isRouteLost() const { return m_state.routeLost; }
    QString routeError() const { return m_state.routeError; }
    QString routeNotice() const { return m_state.routeNotice; }
    QString lineHint() const { return m_state.lineHint; }
    QString currentStreet() const { return m_state.street; }
    bool isPositionEstimated() const { return m_state.estimated; }
    bool isPositionKnown() const { return m_state.hasPosition; }

    /** All instructions up to the destination, with the distances from the current position. This isn't a property,
     * because the whole list would have to be made again each time the vehicle moves. */
    Q_INVOKABLE QStringList directions() const;

    static QString formatDuration(int seconds);
    /** What #sign has */
    static QVariantMap describe(const Signpost &sign, bool isLeft);
    /** What #lanes has, only these ones */
    static QVariantList describe(const Lanes &lanes, const LaneRange &visible);

    /** More lanes than this can't be read at a glance */
    static constexpr std::size_t maxLanes = 8;

   signals:
    void navitChanged();
    void darkChanged();
    void statusChanged();
    void nextTurnChanged();
    void signChanged();
    void lanesChanged();
    void routeHasLanesChanged();
    void progressChanged();
    void routeOutdatedChanged();
    void routeLostChanged();
    void routeErrorChanged();
    void routeNoticeChanged();
    void lineHintChanged();
    void currentStreetChanged();
    void positionEstimatedChanged();
    void positionKnownChanged();
    /** Something has happened that the driver should see for some seconds, see NavitSignals::noticed() */
    void noticed(const QString &text);

   private:
    QPointer<NavitController> m_navit;
    std::unique_ptr<NavigationReader, CoreObjectDeleter> m_reader;
    NavigationSnapshot m_state;
    LaneRange m_visibleLanes; /**< Of the ones in #m_state */
    bool m_dark = false;

    void show(const NavigationSnapshot &snapshot);
    QUrl iconFile(const QString &icon) const;
};
