#pragma once

#include <memory>
#include <optional>
#include <vector>

#include <QAbstractListModel>
#include <QDateTime>
#include <QPoint>
#include <QPointer>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include "core/opening_texts.h"
#include "core/search_service.h"
#include "core/shown_text.h"
#include "navitcontroller.h"
#include "routeplanreader.h"

/**
 * @brief Places along the route that is still ahead, the next one first
 *
 * See find_along_route() for which ones. How much longer the trip takes with one of them is calculated afterwards. That
 * changes only its text and never the order, so there is always the same place under a finger. The rows are other ones
 * if there is another route. rowsMoved() tells that.
 *
 * While the vehicle drives, a detour stays the same until the place where the way to it leaves the route. After that it
 * is calculated again: often there is another crossing for the same place, otherwise the row disappears.
 */
class NavitAlongModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("It belongs to the SearchController")
    /** There is a route, so that something can be found. Stays `true` while another one is calculated. */
    Q_PROPERTY(bool available READ isAvailable NOTIFY availableChanged)
    /** Somebody sees the list. Otherwise it isn't searched again for another route. */
    Q_PROPERTY(bool active READ isActive WRITE setActive NOTIFY activeChanged)
    /** See DrivingState::reduced, only the best places are searched then */
    Q_PROPERTY(bool reduced READ isReduced WRITE setReduced NOTIFY reducedChanged)
    /** What is searched, like "Petrol stations" */
    Q_PROPERTY(QString title READ title NOTIFY titleChanged)
    /** The places are known, so if there are no rows there is nothing. The exact detours can follow. */
    Q_PROPERTY(bool complete READ isComplete NOTIFY completeChanged)
    /** There was no time to look at all of the route */
    Q_PROPERTY(bool partial READ isPartial NOTIFY completeChanged)
    /** The names of the packages that can't be searched, usually empty */
    Q_PROPERTY(QString failedRegion READ failedRegion NOTIFY completeChanged)

   public:
    /** The same names as in NavitPOIModel */
    enum Roles {
        NameRole = Qt::UserRole + 1,
        DistanceRole, /**< How far ahead it is, like "in 23 km" */
        MetersRole,
        IconRole,
        CoordinatesRole,
        DetailRole, /**< Where it is */
        LabelRole,
        OpeningRole, /**< Whether it is open when the vehicle arrives there. Empty if that isn't known. */
        ToneRole,
        DetourRole, /**< Like "+4 min", see NavitHelper::detourText(). Empty for a moment, until it is known. */
        /** The `seconds` of it, -1 as long as they are only roughly known or if there is no way */
        SecondsRole,
        ReachableRole /**< `false` if the router has found no way to it, or none that ends near it */
    };

    explicit NavitAlongModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;

    void setNavit(NavitController *navit);
    bool isAvailable() const { return m_available; }
    bool isActive() const { return m_active; }
    void setActive(bool active);
    bool isReduced() const { return m_reduced; }
    void setReduced(bool reduced);
    QString title() const { return m_title; }
    bool isComplete() const { return m_complete; }
    bool isPartial() const { return m_partial; }
    QString failedRegion() const { return ShownText::joined(m_failed, QStringLiteral(", ")); }

   public slots:
    /** @param ids See SearchCategory::id */
    void searchCategories(const QStringList &ids);
    void searchText(const QString &text);
    /** Make a stop of it, between the destinations where it is on the way. Nothing happens if there is no way to it. */
    void addStop(int row);
    void viewOnMap(int row);
    /** Forget what was searched */
    void reset();

   signals:
    void availableChanged();
    void activeChanged();
    void reducedChanged();
    void titleChanged();
    void completeChanged();
    /** The same ones as of NavitPOIModel */
    void placeRequested(QPoint coordinate, const QString &label, const FoundPlace &place);
    void rowsMoved();
    void aboutToNavigate();

   private:
    struct Row {
        int index = 0; /**< Of the search, see SearchService::detourFound() */
        PlaceAlong place;
        OpeningText opening;
        QString distance;
        /** How long the rest of the trip takes from where the way to the place begins, in seconds. The vehicle is there
         * after what is left more than this. */
        double leftThen = 0;
        std::optional<int> firstDetour = {}; /**< In seconds, before the vehicle has passed the best way */
    };

    QPointer<NavitController> m_navit;
    bool m_available = false;
    bool m_active = false;
    bool m_reduced = false;
    AlongRequest m_request; /**< Empty if there is nothing to search */
    QString m_title;
    std::vector<Row> m_rows;
    double m_left = 0;   /**< RouteGlance::left where the last calculation began */
    quint64 m_route = 0; /**< The one of the last search, 0 if there has to be another one */
    /** The next plan is only for the rows whose way the vehicle has passed */
    bool m_is_updating = false;
    bool m_complete = false;
    bool m_partial = false;
    QStringList m_failed;
    bool m_shows_rough = false; /**< It has taken too long to wait for the exact detours */
    QTimer m_patience;
    QTimer m_updates;
    RoutePlans m_plans{this};
    SearchService m_service{this};

    bool isWanted() const { return !m_request.categories.isEmpty() || !m_request.text.isEmpty(); }
    bool isValid(int row) const { return m_navit && row >= 0 && row < rowCount(); }
    void begin(AlongRequest request, const QString &title);
    void searchAgain();
    void start(const std::shared_ptr<const RoutePlan> &plan);
    void updateRoute();
    void addPlaces(const AlongResults &results);
    void addDetour(int index, StopDetour detour);
    void updateDetours(const RoutePlan &plan);
    static bool hasPassedExit(const Row &row, double passed);
    void removeRow(int row);
    void startUpdates();
    void showRough();
    void updateRows();
    /** Look at the ways that the vehicle has passed */
    void updateExits();
    void describe(Row &row) const;
    static QPoint coordinates(const PlaceAlong &place);
    static bool isSame(const PlaceAlong &a, const PlaceAlong &b);
};
