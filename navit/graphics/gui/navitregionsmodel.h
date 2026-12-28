#pragma once

#include <map>
#include <memory>
#include <optional>
#include <vector>

#include <QList>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include "core/core_thread.h"
#include "core/geo_coord.h"
#include "entriesmodel.h"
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
 * What can be done with a row are the `actions`, for MapsController::run().
 *
 * There can be thousands of regions. They are only sorted when there is another list of them, and while something is
 * loaded only the rows of that region are looked at.
 */
class NavitRegionsModel : public EntriesModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(MapsController *maps READ maps WRITE setMaps NOTIFY mapsChanged)
    /** Only the regions whose name or group has these words, in any language and without accents. All rows if it is
     * empty. */
    Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY searchChanged)
    /** The heading of the list where something can be searched, -1 if there is nothing */
    Q_PROPERTY(int searchRow READ searchRow NOTIFY searchRowChanged)

   public:
    explicit NavitRegionsModel(QObject *parent = nullptr);

    MapsController *maps() const { return m_maps; }
    void setMaps(MapsController *maps);
    QString search() const { return m_search; }
    void setSearch(const QString &search);
    int searchRow() const { return m_search_row; }

    /** Where a map would be useful, see MapPlacesReader */
    void setPlaces(const QList<GeoCoord> &positions, const QList<GeoCoord> &destinations);

   signals:
    void mapsChanged();
    void searchChanged();
    void searchRowChanged();

   private:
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
    QList<GeoCoord> m_positions, m_destinations;
    std::unique_ptr<MapPlacesReader, CoreObjectDeleter> m_reader;
    QTimer m_space_timer;

    void update(bool is_toggled) override;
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
