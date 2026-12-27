#pragma once

#include <memory>
#include <vector>

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

#include "core/bookmarks_store.h"
#include "core/router.h"
#include "navigationstate.h"
#include "navitcontroller.h"

/** @brief Reads the destinations each time they change, belongs to the core thread */
class DestinationReader : public QObject {
    Q_OBJECT

   public:
    explicit DestinationReader(NavitInterface &navit);
    void read();

   signals:
    /** @param started See NavitInterface::startTrip() */
    void destinationsRead(const std::vector<RouteWaypoint> &destinations, bool started);

   private:
    NavitInterface &m_navit;
};

/** @brief Changes the destinations of the route, for QML. See NavigationState for the progress on the way there. */
class RouteController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** The descriptions of the destinations, the next one is the first */
    Q_PROPERTY(QStringList destinations READ destinations NOTIFY destinationsChanged)
    /** Their map coordinates (QPoint) */
    Q_PROPERTY(QVariantList places READ places NOTIFY destinationsChanged)
    /** The map coordinate of the last one */
    Q_PROPERTY(QPoint lastDestination READ lastDestination NOTIFY destinationsChanged)
    /** The driver has started the trip to the destinations, and doesn't only look at the route */
    Q_PROPERTY(bool started READ isStarted NOTIFY startedChanged)
    /** Whether saveDestination() was called for the last destination */
    Q_PROPERTY(bool destinationSaved READ isDestinationSaved NOTIFY destinationSavedChanged)

   public:
    using QObject::QObject;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    QStringList destinations() const;
    QVariantList places() const;
    QPoint lastDestination() const;
    bool isStarted() const { return m_started; }
    bool isDestinationSaved() const { return m_saved; }

    /* Coordinates are the ones of the map */
    Q_INVOKABLE void setDestination(const QString &label, QPoint coordinate);
    /** The same for a place that the driver may have touched by mistake, see NavitInterface::lookAtDestination() */
    Q_INVOKABLE void lookAtDestination(const QString &label, QPoint coordinate);
    /** @param position Index of the stop among the destinations, see bestStopPosition(). If it is negative the stop
     * is where the detour is the shortest on the way there, see NavitInterface::add_stop(). */
    Q_INVOKABLE void addStop(const QString &label, QPoint coordinate, int position);
    /** The position for a stop with the shortest detour in straight lines, see best_stop_position(). It is there at
     * once, also without a route. See StopSuggestion for a better one. */
    Q_INVOKABLE int bestStopPosition(QPoint coordinate) const;
    Q_INVOKABLE void setPosition(QPoint coordinate);
    Q_INVOKABLE void addBookmark(const QString &label, QPoint coordinate);
    /** Make a bookmark of the last destination */
    Q_INVOKABLE void saveDestination();
    /** Only a trip that was started is there again after the next start of the program */
    Q_INVOKABLE void startTrip();
    Q_INVOKABLE void cancelNavigation();
    /** The user doesn't want to go to a destination that he hasn't started to. The trip that he had before goes on, if
     * there was one. It isn't new, so there is no destinationAdded(). */
    Q_INVOKABLE void restoreTrip();
    /** Keep the destinations, because the user may want them back after he has chosen another one */
    Q_INVOKABLE void rememberDestinations();
    /**
     * Go back to the ones of rememberDestinations(). They aren't new, so there is no destinationAdded().
     *
     * @return `false` if there were none, the navigation ends then
     */
    Q_INVOKABLE bool restoreDestinations();

   signals:
    void navitChanged();
    void destinationsChanged();
    void startedChanged();
    void destinationSavedChanged();
    void destinationAdded(const QString &destination, QPoint coordinate);
    void destinationRemoved();
    void navigationFinished();

   private:
    QPointer<NavitController> m_navit;
    std::unique_ptr<DestinationReader, CoreObjectDeleter> m_reader;
    std::vector<RouteWaypoint> m_destinations;
    std::vector<RouteWaypoint> m_remembered; /**< See rememberDestinations() */
    bool m_remembered_started = false;
    bool m_restoring = false; /**< The next ones are the #m_remembered */
    bool m_started = false;
    bool m_saved = false;
    bool m_initialized = false; /**< Destinations that existed before aren't new */

    void setDestinationSaved(bool saved);
    bool setStarted(bool started);
    void setDestinations(const std::vector<RouteWaypoint> &destinations, bool started);
    QPoint showLastDestination(const SavedPlace &destination);
};
