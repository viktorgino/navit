#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include <QAbstractListModel>
#include <QPoint>
#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

#include "core/opening_texts.h"
#include "navitcontroller.h"
#include "placechoice.h"
#include "resultsfinder.h"

/**
 * @brief Everything that is found for the text in the search field, the best one is the first
 *
 * The old rows stay until all of the new ones are there, and a place that is in both keeps its row and its id. So use
 * the id for what the user does with a row, and not its index. If the text means a category, the first row is the one
 * for the list of all its places.
 */
class NavitResultsModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("It belongs to the SearchController")
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** Whether there is a map that can be searched like this. The others only have the search step by step. */
    Q_PROPERTY(bool available READ isAvailable NOTIFY availableChanged)
    /** Whether there is a map that only has the search step by step, so that this one can't find everything */
    Q_PROPERTY(bool otherMaps READ hasOtherMaps NOTIFY availableChanged)
    /** What the user has typed. The search starts when it hasn't changed for a moment. */
    Q_PROPERTY(QString text READ text WRITE setText NOTIFY textChanged)
    /** The search takes so long that the user should see it */
    Q_PROPERTY(bool searching READ isSearching NOTIFY searchingChanged)
    /** The text that the rows are for, empty if there was no search yet. Nothing was found if there are no rows then.
     */
    Q_PROPERTY(QString searchedText READ searchedText NOTIFY resultsChanged)
    /** `false` if there was no time to look for everything. No rows doesn't mean that there is nothing then. */
    Q_PROPERTY(bool complete READ isComplete NOTIFY resultsChanged)
    /** What was searched instead, because there is nothing with all the words. Empty if it was the text of the user. If
     * the rows are #exact it is what searchCorrected() goes back to. */
    Q_PROPERTY(QString correctedText READ correctedText NOTIFY resultsChanged)
    /** `Results for "..."` with the #correctedText, for the user. It also tells if words are missing. */
    Q_PROPERTY(QString correctionTitle READ correctionTitle NOTIFY titlesChanged)
    /** The #correctedText has no typing errors any more, so searchExactly() can find something else. If words were left
     * out it can't: there is nothing that has all of them. */
    Q_PROPERTY(bool corrected READ isCorrected NOTIFY resultsChanged)
    /** The rows are the ones of searchExactly() */
    Q_PROPERTY(bool exact READ isExact NOTIFY resultsChanged)
    /** The title of the category that the text means, like "Petrol stations near Tenby". Empty if there is none. */
    Q_PROPERTY(QString category READ category NOTIFY titlesChanged)
    /** Whether the #category also is the first row, which opens the list of all its places. Only the next results have
     * it. */
    Q_PROPERTY(bool categoryRow READ hasCategoryRow WRITE setCategoryRow NOTIFY categoryRowChanged)
    /** The #category is nearby, the text has no place for it */
    Q_PROPERTY(bool categoryNearby READ isCategoryNearby NOTIFY resultsChanged)
    /** There are points of interest among the rows, so that somebody could want the ones along the route */
    Q_PROPERTY(bool hasPois READ hasPois NOTIFY resultsChanged)
    /** The names of the maps that were searched, and of the ones that can't be read */
    Q_PROPERTY(QStringList searchedRegions READ searchedRegions NOTIFY resultsChanged)
    Q_PROPERTY(QStringList failedRegions READ failedRegions NOTIFY resultsChanged)
    /** An OpenFilter, for NavitPOIModel::searchCategories(): the text asks only for what is open */
    Q_PROPERTY(int openFilter READ openFilter NOTIFY resultsChanged)
    /** See DrivingState::reduced. There are only a few rows then, nothing can be typed and a tap shows the route. */
    Q_PROPERTY(bool reduced READ isReduced WRITE setReduced NOTIFY reducedChanged)
    /** Some rows are missing because of #reduced */
    Q_PROPERTY(bool cut READ isCut NOTIFY cutChanged)
    /**
     * There is a finger on a row, or the menu of a row is open. New results wait until that is over, so that nothing
     * moves under the finger. It ends by itself when the text is emptied.
     */
    Q_PROPERTY(bool held READ isHeld WRITE setHeld NOTIFY heldChanged)

   public:
    enum Roles {
        IdRole = Qt::UserRole + 1, /**< `rowId`, for open() and so on */
        KindRole,
        IconRole,
        NameRole,
        DetailRole,     /**< The second line, see place_detail() */
        OpeningRole,    /**< Whether it is open now, see opening_text(). Empty if that isn't known. */
        ToneRole,       /**< For Theme.openingColor() */
        DistanceRole,   /**< Like "3.4 km", empty if it isn't known */
        CanNavigateRole /**< Whether there should be a button for navigate() beside the row */
    };
    enum Kind { Town, Street, House, Postcode, Poi, Coordinates, Saved, Category };
    Q_ENUM(Kind)

    explicit NavitResultsModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    /** @param choice Has to exist as long as this */
    void setChoice(PlaceChoice *choice) { m_choice = choice; }
    /** Without one nothing is #available */
    void setFinder(std::unique_ptr<ResultsFinder> finder);

    bool isAvailable() const { return m_available; }
    bool hasOtherMaps() const { return m_other_maps; }
    QString text() const { return m_text; }
    void setText(const QString &text);
    bool isSearching() const { return m_searching; }
    QString searchedText() const { return m_results.text; }
    bool isComplete() const { return m_results.is_complete; }
    QString correctedText() const { return m_results.corrected_text; }
    QString correctionTitle() const;
    bool isCorrected() const { return m_results.is_corrected; }
    bool isExact() const { return m_results.is_exact; }
    QString category() const;
    bool isCategoryNearby() const { return m_results.category && m_results.category->place.isEmpty(); }
    bool hasPois() const {
        return std::ranges::any_of(m_results.rows, [](const Row &row) { return row.kind() == Poi; });
    }
    bool hasCategoryRow() const { return m_category_row; }
    void setCategoryRow(bool row);
    QStringList searchedRegions() const { return m_results.searched; }
    QStringList failedRegions() const { return m_results.failed; }
    int openFilter() const { return static_cast<int>(m_results.open); }
    bool isReduced() const { return m_reduced; }
    void setReduced(bool reduced);
    bool isCut() const { return m_rows.size() < m_results.rows.size(); }
    bool isHeld() const { return m_held; }
    void setHeld(bool held);

    /** @return Whether the vehicle and what the map shows are both outside of all maps that can be searched like this.
     * Then the user most likely looks for something in the #otherMaps. */
    Q_INVOKABLE bool isElsewhere() const;

   public slots:
    /** The search field opens: read what the first search needs, it would have to wait for a slow disk otherwise. A
     * search that release() has stopped begins again, and one that was for another place. */
    void prepare();
    /** Nobody sees the search any more: free the memory that it needs. The text and the results stay. */
    void release();
    /** Forget the text and the results */
    void reset();
    /** The vehicle and the clock move, so somebody has to ask for this again, like for
     * NavitPlacesModel::updateDistances(). It also uses another language and other units. What is nearby is searched
     * again if the vehicle is somewhere else now. */
    void updateTexts();
    /** Search for the #text without waiting, for example once more if there was not enough time */
    void search();
    /** Search for the text of the rows as it was typed, without correcting it. Another text is corrected again. */
    void searchExactly();
    /** The way back from searchExactly() */
    void searchCorrected();

    /* What the user does with a row. Nothing happens if there is no row with this id any more. */
    /** Show the card of the place, the house numbers of a street, or the list of the category. A driver gets the route
     * at once. */
    void open(int id);
    /** Show the list of the #category, also if it has no row */
    void openCategory();
    /** The same for the best place. If the search still runs it waits for that, until there is another #text. If
     * something was corrected the user has to see it first, then this only emits correctionShown() the first time. */
    void openBest();
    /** Show the route */
    void navigate(int id);
    void addStop(int id);
    /** The user does something else after openBest(), so it doesn't wait for the results any more. The functions above
     * do the same. */
    void forgetBest() { m_opens_best = false; }

   signals:
    void navitChanged();
    void availableChanged();
    void textChanged();
    void searchingChanged();
    void resultsChanged();
    void titlesChanged(); /**< Of what was found, also if it is only another language */
    void reducedChanged();
    void cutChanged();
    void heldChanged();
    void categoryRowChanged();
    /**
     * @brief A list has to go back to its first row now
     *
     * The rows are about to be the ones for another text, or most of them will be new. The list would stay at a row
     * that isn't important any more, or at the end if there is none of the old ones. It comes before the rows change: a
     * list that is at the beginning stays there, and doesn't have to make all of its new rows at once. It doesn't come
     * if only some rows are different for the same text, the user can go on reading then.
     */
    void topRequested();
    /** openBest() doesn't open what was found for the #correctedText yet. Nothing should be in front of the results. */
    void correctionShown();
    /**
     * @brief The user wants to see a place on the map
     *
     * @param label To save it, see place_label(). Empty if it is only a position.
     * @param place For PlaceController::describe()
     */
    void placeRequested(QPoint coordinate, const QString &label, const FoundPlace &place);
    /** The user wants a street that has house numbers, so he can choose one first. See NavitHousesModel::open() */
    void numbersRequested(const FoundPlace &street);
    /** There will be another destination or stop. This is the last moment to keep the ones that are there. */
    void aboutToNavigate();
    /**
     * @brief The user wants to see all places of a category
     *
     * @param ids See SearchCategory::id. Usually one, but a "garage" sells petrol or repairs cars.
     * @param center Of the map, the closest ones to it are the first
     * @param title For the list, see #category
     */
    void categoryRequested(const QStringList &ids, QPoint center, const QString &title);

   private:
    struct Row {
        int id = 0;
        std::optional<FoundPlace> place; /**< Nothing for the row of the category */
        /* they depend on the layout, the language, the units, the vehicle and #reduced, see describe() */
        QUrl icon;
        QString name;
        QString detail;
        OpeningText opening;
        QString distance;
        bool can_navigate = false;

        Kind kind() const { return place ? static_cast<Kind>(place->kind) : Category; }
    };
    /** What was found for a text */
    struct Results {
        QString text;
        std::vector<Row> rows; /**< All of them, also what a driver doesn't see */
        std::optional<PlaceResults::Category> category;
        QString corrected_text;
        bool is_corrected = false;
        bool leaves_words_out = false;
        OpenFilter open = OpenFilter::None;
        bool is_exact = false;      /**< The texts above are the ones of the search before, for the way back to it */
        bool is_around_map = false; /**< See Here */
        bool is_complete = true;
        QStringList searched;
        QStringList failed;
    };

    /** Results that are close to this are better */
    struct Here {
        std::optional<GeoCoord> place; /**< Nothing if it isn't known */
        bool is_map = false;           /**< It is what the map shows, and not the vehicle */
    };

    QPointer<NavitController> m_navit;
    PlaceChoice *m_choice = nullptr;
    std::unique_ptr<ResultsFinder> m_finder;
    QString m_text;
    Results m_results;
    std::vector<Row> m_rows; /**< What is shown of the #m_results */
    int m_next_id = 1;
    bool m_available = false;
    bool m_other_maps = false;
    bool m_category_row = true;
    bool m_searching = false;
    bool m_reduced = false;
    bool m_held = false;

    /* the search that runs */
    QTimer m_delay;                        /**< Until it starts */
    QTimer m_patience;                     /**< Until the user sees that it takes long */
    int m_number = 0;                      /**< The last one */
    bool m_running = false;                /**< It has no result yet */
    bool m_exact = false;                  /**< See searchExactly() */
    bool m_opens_best = false;             /**< Somebody waits for its result, see openBest() */
    bool m_correction_shown = false;       /**< correctionShown() was there for the #text */
    bool m_prepared = false;               /**< prepare() was called, and nothing was reset since then */
    bool m_released = false;               /**< release() was called, and nobody has come back since then */
    bool m_unfinished = false;             /**< The rows aren't the ones for the #text, release() has stopped it */
    std::vector<MapId> m_searched_maps;    /**< The ones of the last search */
    QStringList m_failed_regions;          /**< Of the last search, see TextRequest::failed_regions */
    qsizetype m_favourites = 0;            /**< How many of its saved places are favourites, the others are recent */
    std::optional<PlaceResults> m_waiting; /**< Its result, while the rows are #held */

    /* for the distances */
    std::optional<GeoCoord> m_vehicle;
    Here m_searched_here; /**< Of the last search */

    void stopSearch();
    bool areOtherMaps(const std::vector<Map> &maps) const;
    void updateMaps();
    std::vector<Map> maps() const;
    Here here() const;
    bool isFarFromSearch() const;
    TextRequest request();
    void addResults(int number, const PlaceResults &results);
    void showResults(const PlaceResults &results);
    void showWaiting();
    void clear();
    void setSearching(bool searching);
    void setResults(Results results);

    void describeRows();
    void describe(Row &row, OpeningTexts &texts) const;
    QUrl iconOf(const Row &row) const;
    static bool isSamePlace(const Row &a, const Row &b);
    void updateRows();
    void replaceRow(std::size_t index, const Row &row);
    static QVariant value(const Row &row, int role);
    std::optional<Row> find(int id) const;
    bool isChosen(const FoundPlace &place, QPoint point) const;
};
