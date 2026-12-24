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
    void destinationsRead(const std::vector<RouteWaypoint> &destinations);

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
    /** Whether saveDestination() was called for the last destination */
    Q_PROPERTY(bool destinationSaved READ isDestinationSaved NOTIFY destinationSavedChanged)

   public:
    using QObject::QObject;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    QStringList destinations() const;
    bool isDestinationSaved() const { return m_saved; }

    /* Coordinates are the ones of the map */
    Q_INVOKABLE void setDestination(const QString &label, QPoint coordinate);
    /** @param position Index of the stop among the destinations, see bestStopPosition() */
    Q_INVOKABLE void addStop(const QString &label, QPoint coordinate, int position);
    /** The position for a stop with the shortest detour, see best_stop_position() */
    Q_INVOKABLE int bestStopPosition(QPoint coordinate) const;
    Q_INVOKABLE void setPosition(QPoint coordinate);
    Q_INVOKABLE void addBookmark(const QString &label, QPoint coordinate);
    /** Make a bookmark of the last destination */
    Q_INVOKABLE void saveDestination();
    Q_INVOKABLE void cancelNavigation();
    /** Keep the destinations, because the user may want them back after he has chosen another one */
    Q_INVOKABLE void rememberDestinations() { m_remembered = m_destinations; }
    /**
     * Go back to the ones of rememberDestinations(). They aren't new, so there is no destinationAdded().
     *
     * @return `false` if there were none, the navigation ends then
     */
    Q_INVOKABLE bool restoreDestinations();

   signals:
    void navitChanged();
    void destinationsChanged();
    void destinationSavedChanged();
    void destinationAdded(const QString &destination, QPoint coordinate);
    void destinationRemoved();
    void navigationFinished();

   private:
    QPointer<NavitController> m_navit;
    std::unique_ptr<DestinationReader, CoreObjectDeleter> m_reader;
    std::vector<RouteWaypoint> m_destinations;
    std::vector<RouteWaypoint> m_remembered; /**< See rememberDestinations() */
    bool m_restoring = false;                /**< The next ones are the #m_remembered */
    bool m_saved = false;
    bool m_initialized = false; /**< Destinations that existed before aren't new */

    void setDestinationSaved(bool saved);
    void setDestinations(const std::vector<RouteWaypoint> &destinations);
    QPoint showLastDestination(const SavedPlace &destination);
};
