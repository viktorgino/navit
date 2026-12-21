#ifndef NAVITSEARCHMODEL_H
#define NAVITSEARCHMODEL_H

#include <array>
#include <optional>

#include <QAbstractListModel>
#include <QPointer>
#include <QPoint>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include "core/search_service.h"
#include "navithelper.h"
#include "navitcontroller.h"

/**
 * @brief Searches for an address step by step
 *
 * The country is selected first, then the town, the street and the house number. The rows are the results of the
 * current step.
 */
class NavitSearchModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(SearchType currentSearchType READ getSearchType WRITE setSearchType NOTIFY searchTypeChanged)
    Q_PROPERTY(QString searchQuery READ getSearchQuery WRITE setSearchQuery NOTIFY searchQueryChanged)
    Q_PROPERTY(QString country READ getCountry NOTIFY addressChanged)
    Q_PROPERTY(QString town READ getTown NOTIFY addressChanged)
    Q_PROPERTY(QString street READ getStreet NOTIFY addressChanged)
    Q_PROPERTY(QString house READ getHouse NOTIFY addressChanged)

   public:
    enum SearchModelRoles { LabelRole = Qt::UserRole + 1, NameRole, IconRole, AddressRole, DistanceRole };

    enum SearchType {
        SearchCountry = static_cast<int>(SearchLevel::Country),
        SearchTown = static_cast<int>(SearchLevel::Town),
        SearchStreet = static_cast<int>(SearchLevel::Street),
        SearchHouse = static_cast<int>(SearchLevel::HouseNumber)
    };
    Q_ENUM(SearchType)

    explicit NavitSearchModel(QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navitController);
    SearchType getSearchType() const { return m_type; }
    /** Go back to a step, to select something else */
    void setSearchType(SearchType type);
    QString getSearchQuery() const { return m_queries[m_type]; }
    /** Starts a search when the text hasn't changed for a moment */
    void setSearchQuery(const QString &query);

   public slots:
    void setAsDestination(int index);
    void setAsPosition(int index);
    void addAsBookmark(int index);
    void addStop(int index, int position);
    /* the same for what is selected */
    void setAddressAsDestination();
    void setAddressAsPosition();
    void addAddressAsBookmark();
    void addAddressStop(int position);
    void viewAddressOnMap();
    void viewResultOnMap(int index);
    /** Go to the next step with a result. The last step sets the destination. */
    void select(int index);
    void reset();

   signals:
    void navitChanged();
    void searchTypeChanged();
    void searchQueryChanged();
    void addressChanged();
    /** The user wants to see a place on the map */
    void placeRequested(QPoint coordinate, QString label);

   private:
    /** Something with a position and a description */
    struct Place {
        QPoint coordinate;
        QString label;
    };

    QPointer<NavitController> m_navit;
    SearchType m_type = SearchCountry;
    std::array<QString, 4> m_queries;
    std::array<std::optional<SearchResult>, 4> m_selected;
    QList<SearchResult> m_results;
    MapCoord m_center; /**< To show the distance of the results */
    SearchService m_service;
    QTimer m_delay;

    void search();
    void clearResults();
    void selectDefaultCountry();
    void addResults(const QList<SearchResult> &results);
    std::vector<SearchResult> pathTo(const SearchResult &result) const;
    std::optional<Place> resultPlace(int index) const;
    std::optional<Place> selectedPlace() const;
    void setDestination(const std::optional<Place> &place);
    void setPosition(const std::optional<Place> &place);
    void addBookmark(const std::optional<Place> &place);
    void addStop(const std::optional<Place> &place, int position);
    void view(const std::optional<Place> &place);

    QString selectedName(SearchType type) const;
    QString getCountry() const { return selectedName(SearchCountry); }
    QString getTown() const { return selectedName(SearchTown); }
    QString getStreet() const { return selectedName(SearchStreet); }
    QString getHouse() const { return selectedName(SearchHouse); }
};

#endif  // NAVITSEARCHMODEL_H
