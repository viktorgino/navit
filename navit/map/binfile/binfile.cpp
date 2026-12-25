/**
 * @file
 * @brief Maps in the binfile format, which are made by maptool
 *
 * A map is divided into tiles of different sizes. An item is in the smallest tile that has room for it, and each tile
 * can refer to smaller ones. See TileArchive for the file and BinfileReader for the content of a tile.
 */

#include <QObject>

#include "NavitMapPlugin.h"
#include "binfile_reader.h"
#include "binfile_search.h"
#include "runtime_paths.h"

namespace {

/** Newer maps can have something that this version doesn't know */
constexpr int max_version = 15;

/** How many items are read to find out what kind of map it is. That takes some milliseconds. */
constexpr int max_checked_items = 100'000;

class BinfileMap : public MapDriver {
   public:
    explicit BinfileMap(std::unique_ptr<TileArchive> archive)
        : m_archive(std::move(archive)), m_is_region(isRegion()) {}

    bool hasTiledSea() const override { return true; }
    bool hasGround() const override { return m_is_region; }

    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const override {
        auto ret = std::make_unique<BinfileReader>(id(), *m_archive);
        ret->start(selection);
        return ret;
    }

    std::unique_ptr<ItemReader> search(const MapSearchQuery &query) const override {
        return BinfileSearch::create(id(), *m_archive, m_last_town, query);
    }

    /** @return Why the map can't be used, empty if it can */
    QString check() const {
        BinfileReader reader(id(), *m_archive);
        reader.start(std::nullopt);
        if (reader.next() != ItemReader::Step::Item)
            return m_archive->isZip() ? QString() : QStringLiteral("the file is not a map");
        if (reader.item().type != type_map_information) return {};
        const std::optional<Attribute> version = reader.first(attr_version);
        if (!version || version->number().value_or(0) <= max_version) return {};
        return QStringLiteral("the map has version %1, this Navit can read maps up to version %2")
            .arg(*version->number())
            .arg(max_version);
    }

   private:
    std::unique_ptr<TileArchive> m_archive;
    const bool m_is_region;
    mutable LastTown m_last_town;

    /**
     * Whether it is the map of a region. Others only have something to draw above it, like height lines, or some
     * places. A region has towns. The others are small or have the same all over, so the first items are enough.
     */
    bool isRegion() const {
        BinfileReader reader(id(), *m_archive);
        if (reader.hasTowns()) return true;
        reader.start(std::nullopt);
        for (int i = 0; i < max_checked_items && reader.next() == ItemReader::Step::Item; i++) {
            const ItemType type = reader.item().type;
            if (type.isStreet() || type.isTown() || type == type_poly_water_tiled) return true;
        }
        return false;
    }
};

}  // namespace

class BinfileMapPlugin : public QObject, public NavitMapFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitMapFactory_iid FILE "binfile.json")
    Q_INTERFACES(NavitMapFactory)

   public:
    MapOpenResult open(const MapOptions &options) override {
        MapOpenResult ret;
        std::unique_ptr<TileArchive> archive = TileArchive::open(NavitPaths::expand(options.path).first(), ret.error);
        if (!archive) return ret;
        auto map = std::make_unique<BinfileMap>(std::move(archive));
        ret.error = map->check();
        if (ret.error.isEmpty()) ret.map = std::move(map);
        return ret;
    }
};

#include "binfile.moc"
