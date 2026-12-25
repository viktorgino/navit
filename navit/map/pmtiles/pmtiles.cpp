/**
 * @file
 * @brief Maps with vector tiles in a PMTiles archive, see docs/pmtiles.rst
 *
 * They only have what is needed to draw the map. See PmtilesArchive for the file, VectorTile for the content of a tile
 * and PmtilesReader for how the items are found.
 */

#include <QObject>

#include "NavitMapPlugin.h"
#include "pmtiles_reader.h"
#include "runtime_paths.h"

namespace {

class PmtilesMap : public MapDriver {
   public:
    explicit PmtilesMap(std::unique_ptr<PmtilesArchive> archive) : m_archive(std::move(archive)) {}

    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const override {
        return std::make_unique<PmtilesReader>(id(), *m_archive, selection);
    }
    /** The streets aren't split at junctions, but at the borders of the tiles, and there is no index for the search */
    bool supports(MapUse use) const override { return use == MapUse::Display; }
    bool hasTile(std::uint64_t number) const override {
        const std::optional<TileAddress> address = TileAddress::fromNumber(number);
        const std::optional<VectorTile> tile = address ? m_archive->read(*address) : std::nullopt;
        /* who asks reads this map as well, then the tile is still in the cache */
        return tile && tile->size() > 0;
    }
    bool hasTiles(const MapSelection &selection) const override {
        return PmtilesReader(id(), *m_archive, selection).hasAllTiles();
    }
    bool hasGround() const override { return true; }

   private:
    std::unique_ptr<PmtilesArchive> m_archive;
};

}  // namespace

class PmtilesMapPlugin : public QObject, public NavitMapFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitMapFactory_iid FILE "pmtiles.json")
    Q_INTERFACES(NavitMapFactory)

   public:
    MapOpenResult open(const MapOptions &options) override {
        MapOpenResult ret;
        std::unique_ptr<PmtilesArchive> archive =
            PmtilesArchive::open(NavitPaths::expand(options.path).first(), ret.error);
        if (archive) ret.map = std::make_unique<PmtilesMap>(std::move(archive));
        return ret;
    }
};

#include "pmtiles.moc"
