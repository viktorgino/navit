#pragma once

#include <optional>
#include <vector>

#include <QAbstractListModel>
#include <QPoint>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include "core/search_service.h"
#include "navitcontroller.h"
#include "placechoice.h"

/**
 * @brief The house numbers of a street, for a page with a button for each of them
 *
 * A row is a line of buttons, so that a view only makes the ones that can be seen, however long the street is. How many
 * of them fit into a line is up to the view, see #columns. The maps are read in the background.
 *
 * It says that a number isn't in the map only if that is sure. Then there is the nearest() one, which the user has to
 * choose: nothing is ever opened instead of what he has typed.
 */
class NavitHousesModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("It belongs to the SearchController")
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** The street and its town, like "High Street, Cardiff". Empty if there is no street. */
    Q_PROPERTY(QString title READ title NOTIFY streetChanged)
    /** What the user has typed, only the numbers that can become this are there */
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    /** How many of the smallest buttons fit beside each other */
    Q_PROPERTY(int columns READ columns WRITE setColumns NOTIFY columnsChanged)
    /** Reading the maps takes so long that the user should see it */
    Q_PROPERTY(bool searching READ isSearching NOTIFY searchingChanged)
    /** The numbers were read. The rows can still be none. */
    Q_PROPERTY(bool loaded READ isLoaded NOTIFY housesChanged)
    /** `false` if some numbers can be missing, because of one of the #failedRegions or because there was no time */
    Q_PROPERTY(bool complete READ isComplete NOTIFY housesChanged)
    Q_PROPERTY(QStringList failedRegions READ failedRegions NOTIFY housesChanged)
    /** The maps have no number at all for the street */
    Q_PROPERTY(bool empty READ isEmpty NOTIFY housesChanged)
    /** The #filter, if it surely isn't one of the numbers. Otherwise empty. */
    Q_PROPERTY(QString missing READ missing NOTIFY shownChanged)
    /** The number that is the closest one to the #filter, if that one wasn't found. Empty if there is none nearby. */
    Q_PROPERTY(QString near READ near NOTIFY shownChanged)
    /** The position of the one that is #near was only estimated */
    Q_PROPERTY(bool nearApproximate READ isNearApproximate NOTIFY shownChanged)

   public:
    enum Roles {
        /**
         * `buttons`, the ones of a line. Each one has the properties
         *  - `houseId`, for choose()
         *  - `text`, the number. With a "~" before it if its position is only estimated: `estimated` is `true` then.
         *  - `hint`, what tells it from another house with the same number. Usually empty.
         *  - `columns`, how many of the #columns it needs
         */
        ButtonsRole = Qt::UserRole + 1,
        /** `wide`: there is only one, which is a text like "Flat 1;Flat 2" and needs all of the line */
        WideRole
    };

    explicit NavitHousesModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    /** @param choice Has to exist as long as this */
    void setChoice(PlaceChoice *choice) { m_choice = choice; }

    QString title() const;
    QString filter() const { return m_filter; }
    void setFilter(const QString &filter);
    int columns() const { return m_columns; }
    void setColumns(int columns);
    bool isSearching() const { return m_searching; }
    bool isLoaded() const { return m_houses.has_value(); }
    bool isComplete() const { return m_houses && m_houses->is_complete; }
    QStringList failedRegions() const { return m_houses ? m_houses->failed : QStringList(); }
    bool isEmpty() const { return m_houses && m_houses->is_complete && m_houses->houses.empty(); }
    QString missing() const { return m_missing; }
    QString near() const;
    bool isNearApproximate() const;

   public slots:
    /** Read the numbers of a street that was found. If the user has typed one that isn't there, he sees that. */
    void open(const FoundPlace &street);
    /** Forget the street */
    void reset();
    /** Once more, for example if there was not enough time */
    void search();

    /* What the user does. Each of these ends with placeRequested(), or with PlaceChoice::chosen(). */
    /** Nothing happens if there is no house with this id any more */
    void choose(int id);
    /** The middle of the street */
    void chooseStreet();
    void chooseNear();
    /** Only if exactly one house has the number that was typed */
    void chooseTyped();

   signals:
    void navitChanged();
    void streetChanged();
    void filterChanged();
    void columnsChanged();
    void searchingChanged();
    void housesChanged();
    /** Something else is #missing or #near */
    void shownChanged();
    /** The rows are about to be the ones for something else, so a list has to go back to the first one */
    void topRequested();
    /** The same as NavitResultsModel::placeRequested() */
    void placeRequested(QPoint coordinate, const QString &label, const FoundPlace &place);

   private:
    /** The buttons of a line. They are the ones of #m_shown from #first on. */
    struct Line {
        std::size_t first = 0;
        std::size_t count = 0;

        bool operator==(const Line &) const = default;
    };

    QPointer<NavitController> m_navit;
    PlaceChoice *m_choice = nullptr;
    SearchService m_service;
    QTimer m_patience; /**< Until the user sees that it takes long */
    bool m_searching = false;

    std::optional<FoundPlace> m_street;
    std::optional<StreetHouses> m_houses;
    int m_first_id = 1; /**< Of the first one of the #m_houses, so that an old id never means another house */
    QString m_filter;
    int m_columns = 5;

    std::vector<std::size_t> m_shown; /**< The indexes of the houses that fit to the #m_filter */
    std::vector<Line> m_lines;
    QString m_missing;
    std::optional<std::size_t> m_near;

    void setSearching(bool searching);
    void setHouses(const StreetHouses &houses);
    void updateShown();
    void updateLines();
    int columnsOf(const StreetHouses::House &house) const;
    void request(const FoundPlace &place);
};
