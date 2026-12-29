#pragma once

#include <QAbstractListModel>
#include <QDeadlineTimer>
#include <QPointer>
#include <QtQml/qqmlregistration.h>

#include "core/opening_texts.h"
#include "core/search_service.h"
#include "core/shown_text.h"
#include "minutetimer.h"
#include "navithelper.h"
#include "navitcontroller.h"
#include "placechoice.h"

/**
 * @brief Points of interest around a position, the closest ones are the first
 *
 * They come from all packages nearby and from the other maps, see search_pois(). With a package the list gets longer
 * when somebody scrolls to its end.
 */
class NavitPOIModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** Search around the vehicle instead of the center of the map, and tell the distance from there */
    Q_PROPERTY(bool aroundVehicle MEMBER m_around_vehicle NOTIFY aroundVehicleChanged)
    /** The search has ended, so if there are no rows there is nothing */
    Q_PROPERTY(bool complete READ isComplete NOTIFY completeChanged)
    /** How far was searched, like "50 km" */
    Q_PROPERTY(QString searchedDistance READ searchedDistance NOTIFY completeChanged)
    /** The names of the packages nearby that can't be searched, usually empty */
    Q_PROPERTY(QString failedRegion READ failedRegion NOTIFY completeChanged)
    /** Whether a map of the place was searched, see PoiSummary::has_map */
    Q_PROPERTY(bool hasMap READ hasMap NOTIFY completeChanged)
    /** Whether it is known of any of them if it is open now. #openOnly is of no use otherwise. */
    Q_PROPERTY(bool hasHours READ hasHours NOTIFY hasHoursChanged)
    /** Leave out what is closed. The places without hours come after all that are open and say so: they may be open,
     * and in many regions these are most of them. Is `false` again for the next search. */
    Q_PROPERTY(bool openOnly READ isOpenOnly WRITE setOpenOnly NOTIFY openOnlyChanged)
    /** The list is for a text like "petrol station 24 hours", so #openOnly is about the ones that are always open */
    Q_PROPERTY(bool alwaysOpen READ isAlwaysOpen NOTIFY openOnlyChanged)
   public:
    enum POIModelRoles {
        NameRole = Qt::UserRole + 1, /**< What was searched if it has no name */
        TypeRole,
        DistanceRole, /**< Like "3.4 km" */
        MetersRole,
        IconRole, /**< The one that it has on the map, see placeicons.h */
        CoordinatesRole,
        DetailRole, /**< Where it is */
        LabelRole,
        OpeningRole, /**< Whether it is open now, see opening_text(). Empty if that isn't known. */
        ToneRole     /**< For Theme.openingColor() */
    };

    explicit NavitPOIModel(QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;
    bool canFetchMore(const QModelIndex &parent) const override;
    void fetchMore(const QModelIndex &parent) override;
    /** To ask the package for the details of a place. None if it is from another map. */
    PlaceRef reference(int index) const { return isValid(index) ? poiAt(index).ref : PlaceRef(); }
    /** Also if there can still be an open one, see fetchOpen() */
    bool isComplete() const { return m_complete && !(m_open_only && m_rows.isEmpty() && m_service.isRunning()); }
    QString searchedDistance() const;
    QString failedRegion() const { return ShownText::joined(m_summary.failed, QStringLiteral(", ")); }
    bool hasMap() const { return m_summary.has_map; }
    bool hasHours() const { return m_has_hours; }
    bool isOpenOnly() const { return m_open_only; }
    void setOpenOnly(bool open_only);
    bool isAlwaysOpen() const { return m_filter == OpenFilter::Always; }
    /** @param choice Has to exist as long as this */
    void setChoice(PlaceChoice *choice) { m_choice = choice; }

   public slots:
    /**
     * @param filter Name of the item type to search for, empty for all points of interest
     * @param title What the user calls one of these, for the ones that have no name
     * @param distance From the center of the map that is shown, or from the vehicle, see #aroundVehicle. In meters. A
     * package is always searched further, see PoiRequest.
     */
    void search(const QString &filter, const QString &title = QString(), int distance = 15000);
    /**
     * @brief Search all places of some categories around any place, also one that is on no map now
     * @param ids See SearchCategory::id
     * @param filter An OpenFilter. The list begins with #openOnly for it, if the hours of any place are known.
     */
    void searchCategories(const QStringList &ids, QPoint center, int filter = 0);
    /**
     * @brief Search around the place that the user thinks of, see NavitHelper::surroundings()
     * @param ids See SearchCategory::id. All points of interest if there are none.
     * @return The title for the list, like "Petrol stations nearby"
     */
    QString searchNearby(const QStringList &ids);
    /** Show the route. The list stays, somebody may come back to it. */
    void setAsDestination(int index);
    void setAsPosition(int index);
    void addAsBookmark(int index);
    void addStop(int index);
    void viewOnMap(int index);
    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    void reset();

   signals:
    void navitChanged();
    void aroundVehicleChanged();
    void completeChanged();
    void hasHoursChanged();
    void openOnlyChanged();
    /**
     * @brief The user wants to see a place on the map
     *
     * @param place For PlaceController::describe(). Only the one of a package has a reference.
     */
    void placeRequested(QPoint coordinate, const QString &label, const FoundPlace &place);
    /** Rows have come before others, so there can be another place under a finger. Not after setOpenOnly(). */
    void rowsMoved();
    /** The same as NavitResultsModel::aboutToNavigate() */
    void aboutToNavigate();

   private:
    QPointer<NavitController> m_navit;
    PlaceChoice *m_choice = nullptr;
    struct Entry {
        PoiResult poi;
        OpeningText opening;
        OpeningState::Kind state = OpeningState::Kind::Unknown;
        bool is_wanted = false; /**< For #m_filter */
    };
    QList<Entry> m_pois;       /**< All that were found */
    QList<qsizetype> m_rows;   /**< The ones that are shown */
    qsizetype m_open_rows = 0; /**< With #m_open_only, the others are the ones without hours */
    bool m_open_only = false;
    OpenFilter m_filter = OpenFilter::Now; /**< What #m_open_only means */
    bool m_starts_open_only = false;       /**< As soon as the state of a place is known */
    bool m_has_hours = false;
    MinuteTimer m_minutes{this};
    SearchService m_service{this};
    bool m_around_vehicle = false;
    PoiRequest m_request; /**< The last one */
    QString m_title;      /**< Empty for searchCategories(), there can be several kinds of places */
    PoiSummary m_summary; /**< Of the last search that is complete */
    bool m_complete = false;
    qsizetype m_last_count = 0; /**< Number of rows before the #m_request */
    QDeadlineTimer m_pause;     /**< No more rows until then */

    void updateMaps();
    void start();
    void addResults(QList<PoiResult> results);
    void insertRows(qsizetype place, const QList<qsizetype> &pois);
    void showPois(qsizetype first);
    void fetchOpen();
    void updateOpening();
    void describe(Entry &entry, OpeningTexts &texts) const;
    void updateHasHours();
    void clear();
    void finish(const PoiSummary &summary);
    bool isValid(int index) const { return m_navit && index >= 0 && index < m_rows.size(); }
    const PoiResult &poiAt(int index) const { return m_pois[m_rows[index]].poi; }
    QString name(const PoiResult &poi) const;
    QString label(const PoiResult &poi) const;
    static QString address(const PoiResult &poi);
    QString detail(const PoiResult &poi) const;
    bool isChosen(const PoiResult &poi) const;
};
