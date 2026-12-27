#pragma once

#include <map>
#include <memory>
#include <optional>
#include <vector>

#include <QAbstractListModel>
#include <QList>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include "core/core_thread.h"
#include "core/geo_coord.h"
#include "mapscontroller.h"

/** @brief Reads where the vehicle is and where it will be. Belongs to the core thread, like NavigationReader. */
class MapPlacesReader : public QObject {
    Q_OBJECT

   public:
    explicit MapPlacesReader(NavitInterface &navit);
    void read();

   signals:
    /** Where a map is needed: the last known position of the vehicle, and the destinations. Not the ones that an open
     * map has already. */
    void placesRead(const QList<GeoCoord> &positions, const QList<GeoCoord> &destinations);

   private:
    NavitInterface &m_navit;
    bool m_has_position = false;
};

/**
 * @brief The rows of the screen for maps: what is installed first, then what can be loaded
 *
 * It is a tree, but the rows are a flat list with a `depth`, because a view of Qt Quick can only show that. A group has
 * its regions below it while it is open.
 *
 * A row never becomes another one. What is new is inserted, and only the content of a row changes while something is
 * loaded. So a view stays where it is, and a finger that is on its way finds the button that it was meant for.
 *
 * What can be done with a row are the `actions`, for MapsController::run().
 *
 * There can be thousands of regions. They are only sorted when there is another list of them, and while something is
 * loaded only the rows of that region are looked at.
 */
class NavitRegionsModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(MapsController *maps READ maps WRITE setMaps NOTIFY mapsChanged)
    /** Only the regions whose name or group has these words, in any language and without accents. All rows if it is
     * empty. */
    Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY searchChanged)
    /** The heading of the list where something can be searched, -1 if there is nothing */
    Q_PROPERTY(int searchRow READ searchRow NOTIFY searchRowChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)

   public:
    enum Roles {
        KindRole = Qt::UserRole + 1, /**< `heading`, `group`, `region`, `file`, `switch` or `message` */
        KeyRole,                     /**< Different for each row, and always the same for it */
        RegionRole,                  /**< For MapsController::run(). The path of a `file`. */
        DepthRole,
        NameRole,
        DetailRole,
        ProblemRole,  /**< What is wrong. Empty if nothing is. */
        AdviceRole,   /**< What to do about the problem */
        MoreRole,     /**< What is only shown while the row is open */
        ProgressRole, /**< From 0 to 1, or -1 if there is none */
        OpenRole,
        CanOpenRole,
        ActionRole,      /**< The most important thing to do with it, a map with `action` and `text`. Can be empty. */
        MoreActionsRole, /**< A list of them. For a region only while the row is open. */
        ActiveRole,      /**< Of a `switch`. Its `action` changes that. */
    };

    explicit NavitRegionsModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;

    MapsController *maps() const { return m_maps; }
    void setMaps(MapsController *maps);
    QString search() const { return m_search; }
    void setSearch(const QString &search);
    int searchRow() const { return m_search_row; }
    int count() const { return static_cast<int>(m_rows.size()); }

    /** Where a map would be useful, see MapPlacesReader */
    void setPlaces(const QList<GeoCoord> &positions, const QList<GeoCoord> &destinations);

    /** Open or close a group, or the details of a region */
    Q_INVOKABLE void toggle(int row);
    /** @return -1 if there is no such row */
    int rowOf(const QString &key) const;

   signals:
    void mapsChanged();
    void searchChanged();
    void searchRowChanged();
    void countChanged();
    /** Rows were added, removed or moved without a toggle() */
    void entriesMoved();

   private:
    enum class Kind { Heading, Group, Region, File, Switch, Message };
    struct Action {
        QString action, text;
        bool operator==(const Action &) const = default;
    };
    struct Row {
        Kind kind = Kind::Message;
        QString key = {}, region = {};
        int depth = 0;
        QString note = {}; /**< Goes before the rest of the #detail */
        QString name = {}, detail = {}, problem = {}, advice = {}, more = {};
        double progress = -1;
        bool is_open = false, can_open = false, is_active = false;
        Action action = {};
        std::vector<Action> more_actions = {};
        bool operator==(const Row &) const = default;
    };
    struct Suggestion {
        const MapRegion *region;
        QString reason;
    };
    using Regions = std::vector<const MapRegion *>;

    QPointer<MapsController> m_maps;
    QString m_search;
    QStringList m_words; /**< Of the #m_search */
    int m_search_row = -1;
    /* The MapsController::regions(), as long as they have the #m_revision. All of them are sorted by name. */
    int m_revision = -1;
    Regions m_sorted;
    std::map<QString, Regions> m_groups; /**< Without the ones that the server doesn't have */
    /** All names of a region in the form for the search. Empty until somebody searches. */
    std::map<QString, QStringList> m_names;
    std::optional<qint64> m_space; /**< MapManager::availableSpace() */
    std::vector<Row> m_rows;
    QSet<QString> m_open; /**< The keys of rows, also of ones that aren't there now */
    QList<GeoCoord> m_positions, m_destinations;
    std::unique_ptr<MapPlacesReader, CoreObjectDeleter> m_reader;
    QTimer m_space_timer;

    void update(bool is_toggled = false);
    void updateRegion(const QString &region);
    void updateMove();
    void sortRegions();
    void readNames();
    std::vector<Row> makeRows() const;
    void addStorage(std::vector<Row> &rows, const Regions &own) const;
    void addPlaces(std::vector<Row> &rows) const;
    Row moveRow() const;
    void addFiles(std::vector<Row> &rows) const;
    void addServer(std::vector<Row> &rows) const;
    void addUpdateSettings(std::vector<Row> &rows) const;
    void addTree(std::vector<Row> &rows, const QString &group, int depth) const;
    void addMatches(std::vector<Row> &rows) const;
    Row regionRow(const MapRegion &region, const QString &section, int depth = 0, const QString &note = {}) const;
    void describe(Row &row, const MapRegion &region) const;
    std::vector<Suggestion> suggestions() const;
    bool matches(const MapRegion &region) const;
};
