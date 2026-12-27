#pragma once

#include <memory>
#include <optional>

#include <QAbstractListModel>
#include <QList>
#include <QPoint>
#include <QPointer>
#include <QtQml/qqmlregistration.h>

#include "core/core_thread.h"
#include "core/route.h"
#include "core/route_options.h"
#include "navitcontroller.h"

/** @brief A route that the driver can choose. The only part of the core in it is the route, which never changes. */
struct RouteChoice {
    quint64 number = 0; /**< See RouteResult::number */
    int seconds = 0;    /**< From the vehicle to the destination */
    int meters = 0;
    RoadKindLengths roads; /**< Also from the vehicle, but the street where it is counts until its end */
    /** A street that isn't open for everybody, see RouteResult::activeClosure(). Also only from the vehicle on. */
    std::optional<StreetClosure> closure;
    RoadKinds unavoidable; /**< See RouteResult::unavoidable(), what the vehicle has passed isn't part of it */
    bool current = false;
    QList<QPoint> places; /**< Map coordinates for its label, where no other route is, the best one first */
    std::shared_ptr<const RouteResult> route;

    bool operator==(const RouteChoice &) const = default;
};

/**
 * @brief Reads the routes each time they change, or the position on them
 *
 * Belongs to the core thread, like NavigationReader.
 */
class RouteChoicesReader : public QObject {
    Q_OBJECT

   public:
    explicit RouteChoicesReader(NavitInterface &navit);
    void read();

   signals:
    void choicesRead(const QList<RouteChoice> &choices, bool imperial);
    /** Whether a route is being calculated now */
    void calculatingRead(bool calculating);

   private:
    NavitInterface &m_navit;
    /* what the vehicle has passed of the current route, so that not all of it has to be read for each position */
    quint64 m_route = 0;
    std::size_t m_segment = 0;
    RoadKindLengths m_passed;
    /* the places for the labels are only searched again if there are other routes */
    std::vector<std::shared_ptr<const RouteResult>> m_routes;
    std::vector<QList<QPoint>> m_places;

    void updatePassed(const RouteResult &route, const RouteProgress &progress);
};

/**
 * @brief The routes to the destination, the best one first
 *
 * The current route is always part of it, also if there is no other one. More routes can follow while the first one is
 * already shown, they are added at the end: a row that the driver is about to touch never becomes another route. All
 * rows are only replaced (modelReset()) by a new calculation. A route disappears when the vehicle has passed the place
 * where it turns off. The list is empty while there is no route.
 */
class NavitAlternativesModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    /** The row of the route that is used, -1 if there is none */
    Q_PROPERTY(int currentRow READ currentRow NOTIFY currentRowChanged)
    /** A new route is being calculated. The rows are still the ones from before, or there are none. */
    Q_PROPERTY(bool calculating READ isCalculating NOTIFY calculatingChanged)

   public:
    enum Roles {
        TimeRole = Qt::UserRole + 1, /**< Like "1 h 20 min" */
        SecondsRole,
        DistanceRole, /**< Like "20 km" */
        MetersRole,
        TimeDifferenceRole,     /**< To the first route, like "+5 min". Empty for the first one. */
        SecondsDifferenceRole,  /**< It can also be negative, the first one isn't always the fastest */
        DistanceDifferenceRole, /**< Like "-3.5 km" */
        MetersDifferenceRole,
        NoticesRole, /**< What the driver should know before he chooses it, like "Includes a toll road (27 km)" */
        /** Whether it uses something that the driver wants to avoid, because there is no better way. Or a street that
         * he maybe isn't allowed to use. */
        UnwantedRole,
        CurrentRole,
        PlacesRole, /**< Map coordinates (QPoint) for a label, where the other routes aren't, the best one first */
    };

    explicit NavitAlternativesModel(QObject *parent = nullptr) : QAbstractListModel(parent) {}

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    int count() const { return static_cast<int>(m_choices.size()); }
    int currentRow() const;
    bool isCalculating() const { return m_calculating; }

    /** Use this route from now on */
    Q_INVOKABLE void select(int row);
    /**
     * @brief Find the route that is closest to a map coordinate
     *
     * @param radius In units of the map, a route has to be closer than this
     * @return The row, the one of the current route where several use the same street, or -1
     */
    Q_INVOKABLE int rowAt(QPoint coordinate, double radius) const;

   signals:
    void navitChanged();
    void countChanged();
    void currentRowChanged();
    void calculatingChanged();

   protected:
    void show(QList<RouteChoice> choices, bool imperial);

   private:
    QPointer<NavitController> m_navit;
    std::unique_ptr<RouteChoicesReader, CoreObjectDeleter> m_reader;
    QList<RouteChoice> m_choices;
    bool m_imperial = false;
    bool m_calculating = false;

    void setCalculating(bool calculating);
    QStringList notices(const RouteChoice &choice) const;
    /** The driver had chosen another way, see RouteResult::hasLeftChosenWay */
    static bool isOtherWay(const RouteChoice &choice);
};
