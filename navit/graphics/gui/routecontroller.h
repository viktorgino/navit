#ifndef ROUTECONTROLLER_H
#define ROUTECONTROLLER_H

#include <memory>

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

#include "navigationstate.h"
#include "navitcontroller.h"

/** @brief Reads the destinations each time they change, belongs to the core thread */
class DestinationReader : public QObject {
    Q_OBJECT

   public:
    explicit DestinationReader(NavitInterface &navit);
    void read();

   signals:
    void destinationsRead(const QStringList &labels);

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

   public:
    using QObject::QObject;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    QStringList destinations() const { return m_destinations; }

    /* Coordinates are the ones of the map */
    Q_INVOKABLE void setDestination(const QString &label, QPoint coordinate);
    Q_INVOKABLE void addStop(const QString &label, QPoint coordinate, int position);
    Q_INVOKABLE void setPosition(QPoint coordinate);
    Q_INVOKABLE void addBookmark(const QString &label, QPoint coordinate);
    /** The address that is the closest to a place */
    Q_INVOKABLE QString getAddress(QPoint coordinate) const;
    Q_INVOKABLE void cancelNavigation();

   signals:
    void navitChanged();
    void destinationsChanged();
    void destinationAdded(const QString &destination);
    void destinationRemoved();
    void navigationFinished();

   private:
    QPointer<NavitController> m_navit;
    std::unique_ptr<DestinationReader, CoreObjectDeleter> m_reader;
    QStringList m_destinations;
    bool m_initialized = false; /**< Destinations that existed before aren't new */

    void setDestinations(const QStringList &destinations);
    void showLastDestination();
};

#endif  // ROUTECONTROLLER_H
