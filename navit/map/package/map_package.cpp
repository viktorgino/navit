/**
 * @file
 * @brief Searches in the index of a map package, see docs/package.rst
 *
 * It has nothing that could be drawn or driven on, the other parts of a package have drivers of their own. See
 * PackageIndex for what is found, and SafeDatabase for how the file is opened.
 */

#include <QObject>

#include "NavitMapPlugin.h"
#include "map/package/package_index.h"

namespace {

class PackageIndexMap : public MapDriver {
   public:
    explicit PackageIndexMap(const QString &path) : m_index(path) {}

    bool supports(MapUse use) const override { return use == MapUse::Search; }
    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &) const override { return nullptr; }
    const PlaceIndex *placeIndex() const override { return &m_index; }

   private:
    PackageIndex m_index;
};

}  // namespace

class PackageMapPlugin : public QObject, public NavitMapFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitMapFactory_iid FILE "map_package.json")
    Q_INTERFACES(NavitMapFactory)

   public:
    /** Only the first search opens the file, so this always works. The path is the one of Map::open(), without
     * variables. */
    MapOpenResult open(const MapOptions &options) override {
        return {.map = std::make_unique<PackageIndexMap>(options.path), .error = {}};
    }
};

#include "map_package.moc"
