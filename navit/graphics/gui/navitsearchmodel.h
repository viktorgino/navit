#pragma once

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
#include "placechoice.h"

/**
 * @brief Searches for an address step by step
 *
 * The country is selected first, then the town, the street and the house number. The rows are the results of the
 * current step. It works the same way with all kinds of maps, see TextSearch::findStep().
 */
class NavitSearchModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(SearchType currentSearchType READ getSearchType WRITE setSearchType NOTIFY searchTypeChanged)
    Q_PROPERTY(QString searchQuery READ getSearchQuery WRITE setSearchQuery NOTIFY searchQueryChanged)
    Q_PROPERTY(bool bestFirst READ isBestFirst WRITE setBestFirst NOTIFY bestFirstChanged)
    Q_PROPERTY(QString country READ getCountry NOTIFY addressChanged)
    Q_PROPERTY(QString town READ getTown NOTIFY addressChanged)
    Q_PROPERTY(QString street READ getStreet NOTIFY addressChanged)
    Q_PROPERTY(QString house READ getHouse NOTIFY addressChanged)
    /** The rows are everything that there is for #searchedText, so it is known if there is nothing. It isn't set while
     * something is searched, or if there is nothing to search for. */
    Q_PROPERTY(bool complete READ isComplete NOTIFY summaryChanged)
    Q_PROPERTY(QString searchedText READ getSearchedText NOTIFY summaryChanged)
    /** Tells the user that this is searched instead, because nothing is called like his text. Empty most of the time.
     */
    Q_PROPERTY(QString correctionTitle READ correctionTitle NOTIFY summaryChanged)
    /** There are far more places than rows, a longer text helps */
    Q_PROPERTY(bool hasMore READ hasMore NOTIFY summaryChanged)
    /** The regions that can't be searched (now) */
    Q_PROPERTY(QStringList failedRegions READ getFailedRegions NOTIFY summaryChanged)

   public:
    enum SearchModelRoles {
        LabelRole = Qt::UserRole + 1,
        NameRole,
        IconRole,     /**< None, all results of a step are the same kind of place */
        DetailRole,   /**< The address */
        DistanceRole, /**< Like "3.4 km", empty if it isn't known */
        MetersRole    /**< Negative if it isn't known */
    };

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
    /** @param choice Has to exist as long as this */
    void setChoice(PlaceChoice *choice) { m_choice = choice; }
    SearchType getSearchType() const { return m_type; }
    /** Go back to a step, to select something else */
    void setSearchType(SearchType type);
    QString getSearchQuery() const { return m_queries[m_type]; }
    /** Starts a search when the text hasn't changed for a moment */
    void setSearchQuery(const QString &query);
    bool isBestFirst() const { return m_best_first; }
    /**
     * @brief Sort the results as soon as all of them are found
     *
     * They have the order of the map otherwise. That is enough for a list that can be scrolled, but not if only the
     * first ones are shown. This is for a driver, so that the distances are the ones from the vehicle then, and not
     * from the center of the map.
     */
    void setBestFirst(bool bestFirst);
    bool isComplete() const { return m_summary.has_value(); }
    QString getSearchedText() const { return m_searched_text; }
    QString correctionTitle() const;
    bool hasMore() const;
    QStringList getFailedRegions() const { return m_summary ? m_summary->failed : QStringList(); }

   public slots:
    /** @return Whether this is possible, a country has no position */
    bool setAsDestination(int index);
    void setAsPosition(int index);
    void addAsBookmark(int index);
    void addStop(int index);
    /* the same for what is selected */
    void setAddressAsDestination();
    void setAddressAsPosition();
    void addAddressAsBookmark();
    void addAddressStop();
    void viewAddressOnMap();
    void viewResultOnMap(int index);
    /** Go to the next step with a result. The last step sets the destination, or the place is chosen: then the step
     * stays, because the user may not want it after all. */
    void select(int index);
    void reset();
    /** The user is about to type, so everything that the first search needs is read already */
    void prepare();
    /**
     * @brief Somebody goes on with this later: go back to the last step with a text
     *
     * It would look like a new search otherwise, but only find something in a town that was selected before.
     */
    void goBackToText();

   signals:
    void navitChanged();
    void searchTypeChanged();
    void searchQueryChanged();
    void addressChanged();
    void bestFirstChanged();
    void summaryChanged();
    /** The results that were already there have another order now */
    void sorted();
    /** The user wants to see a place on the map */
    void placeRequested(QPoint coordinate, QString label);

   private:
    /** Something with a position and a description */
    struct Place {
        QPoint coordinate;
        QString label;
    };

    QPointer<NavitController> m_navit;
    PlaceChoice *m_choice = nullptr;
    SearchType m_type = SearchCountry;
    std::array<QString, 4> m_queries;
    std::array<std::optional<SearchResult>, 4> m_selected;
    QList<SearchResult> m_results;
    std::optional<MapCoord> m_center; /**< To show the distance of the results */
    SearchService m_service;
    QTimer m_delay;
    bool m_best_first = false;

    std::vector<MapId> m_searched; /**< The maps of the last search */
    QString m_searched_text;
    std::optional<StepSummary> m_summary; /**< Of the current rows, when all of them are there */

    void search();
    void updateMaps();
    void clearResults();
    void updateCenter();
    std::optional<double> distanceTo(const SearchResult &result) const;
    void sortResults();
    void setSummary(const std::optional<StepSummary> &summary);
    void selectDefaultCountry();
    void addResults(const QList<SearchResult> &results);
    std::vector<SearchResult> pathTo(const SearchResult &result) const;
    std::optional<Place> resultPlace(int index) const;
    std::optional<Place> selectedPlace() const;
    bool isChosen(const std::optional<Place> &place) const;
    void setDestination(const std::optional<Place> &place);
    void setPosition(const std::optional<Place> &place);
    void addBookmark(const std::optional<Place> &place);
    void addStop(const std::optional<Place> &place);
    void view(const std::optional<Place> &place);

    QString selectedName(SearchType type) const;
    QString getCountry() const { return selectedName(SearchCountry); }
    QString getTown() const { return selectedName(SearchTown); }
    QString getStreet() const { return selectedName(SearchStreet); }
    QString getHouse() const { return selectedName(SearchHouse); }
};
