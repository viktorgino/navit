#pragma once

#include <optional>

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QString>
#include <QtQml/qqmlregistration.h>

#include "core/search_service.h"
#include "navitcontroller.h"
#include "routeplanreader.h"

/** @brief Tells on the card of a place what it would change if this place was a stop of the current route, for QML */
class StopSuggestion : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** The map coordinate of the place */
    Q_PROPERTY(QPoint place READ place WRITE setPlace NOTIFY placeChanged)
    /** Nothing is calculated otherwise */
    Q_PROPERTY(bool active READ isActive WRITE setActive NOTIFY activeChanged)
    /**
     * Index among the destinations for the shortest detour on the streets of the route
     *
     * It is -1 if there is no route, or if the place is too far away from it to be sure.
     */
    Q_PROPERTY(int position READ position NOTIFY suggested)
    /** How much longer the trip takes with the stop, see NavitHelper::detourText(). Empty if it isn't known (yet). */
    Q_PROPERTY(QString detour READ detour NOTIFY suggested)
    /** How far ahead the place is on the way of the route, like in the list of the places along it: "in 49 km". Empty
     * if it isn't near the route, or if the vehicle would have to turn around. */
    Q_PROPERTY(QString distance READ distance NOTIFY distanceChanged)
    /** `false` as soon as it is known that there is no way to the place. The trip would end with such a stop. */
    Q_PROPERTY(bool reachable READ isReachable NOTIFY suggested)

   public:
    explicit StopSuggestion(QObject *parent = nullptr);

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    QPoint place() const { return m_place; }
    void setPlace(QPoint place);
    bool isActive() const { return m_active; }
    void setActive(bool active);
    int position() const { return m_stop ? m_stop->position : -1; }
    QString detour() const;
    QString distance() const { return m_distance; }
    bool isReachable() const { return !m_stop || !m_stop->detour || m_stop->detour->isReachable; }

   signals:
    void navitChanged();
    void placeChanged();
    void activeChanged();
    void suggested();
    void distanceChanged();

   private:
    QPointer<NavitController> m_navit;
    QPoint m_place;
    bool m_active = false;
    quint64 m_route = 0; /**< The one that the suggestion is for */
    std::optional<StopOnRoute> m_stop;
    QString m_distance;
    RoutePlans m_plans{this};
    SearchService m_service{this};

    void update();
    void show(const std::optional<StopOnRoute> &stop);
    void updateDistance();
};
