#include "tile_index.h"

#include <algorithm>
#include <cstring>
#include <string_view>

#include <valhalla/baldr/graphid.h>
#include <valhalla/baldr/graphtileheader.h>
#include <valhalla/baldr/tilehierarchy.h>
#include <valhalla/valhalla.h>

namespace {

using valhalla::baldr::GraphId;
using valhalla::baldr::GraphTileHeader;
using valhalla::baldr::TileHierarchy;

constexpr std::size_t block_size = 512; /**< Everything in a tar file begins at a multiple of it */
constexpr std::size_t max_tiles = 100000;
constexpr std::size_t max_tile_size = std::size_t{256} << 20;

struct IndexEntry {
    uint64_t offset;
    uint32_t id;
    uint32_t size;
};
static_assert(sizeof(IndexEntry) == 16);

/** The size of the first file of a tar file if that has the right name, otherwise 0 */
std::size_t index_size(std::span<const std::byte> file) {
    constexpr std::string_view name("index.bin\0", 10);
    constexpr std::size_t size_offset = 124, type_offset = 156, magic_offset = 257;
    if (file.size() < block_size) return 0;
    const std::string_view header(reinterpret_cast<const char *>(file.data()), block_size);
    if (!header.starts_with(name) || header.substr(magic_offset, 5) != "ustar") return 0;
    if (header[type_offset] != '0' && header[type_offset] != '\0') return 0;
    std::size_t ret = 0;
    for (const char c : header.substr(size_offset, 11)) {
        if (c < '0' || c > '7') return 0;
        ret = ret * 8 + static_cast<std::size_t>(c - '0');
    }
    return ret;
}

bool is_known(uint32_t id) {
    const GraphId tile(id);
    const auto &levels = TileHierarchy::levels();
    /* the higher bits are for a road or a junction in the tile */
    return tile.level() < levels.size() && tile.id() == 0 &&
           tile.tileid() < static_cast<uint32_t>(levels[tile.level()].tiles.TileCount());
}

std::optional<TileIndexError> check_index(const std::vector<IndexEntry> &entries, std::size_t data, std::size_t end) {
    std::vector<const IndexEntry *> sorted;
    std::vector<uint32_t> ids;
    for (const IndexEntry &entry : entries) {
        if (entry.size > max_tile_size) return TileIndexError::TooManyTiles;
        if (entry.offset % block_size != 0 || entry.offset < data || entry.offset > end ||
            entry.size > end - entry.offset || entry.size < sizeof(GraphTileHeader) || !is_known(entry.id))
            return TileIndexError::DamagedIndex;
        sorted.push_back(&entry);
        ids.push_back(entry.id);
    }
    std::ranges::sort(sorted, {}, &IndexEntry::offset);
    for (std::size_t i = 1; i < sorted.size(); i++) {
        if (sorted[i - 1]->offset + sorted[i - 1]->size > sorted[i]->offset) return TileIndexError::DamagedIndex;
    }
    std::ranges::sort(ids);
    if (std::ranges::adjacent_find(ids) != ids.end()) return TileIndexError::DamagedIndex;
    return std::nullopt;
}

}  // namespace

TileIndex read_tile_index(std::span<const std::byte> file, std::optional<uint64_t> dataset) {
    TileIndex ret;
    const std::size_t size = index_size(file);
    if (size == 0 || size % sizeof(IndexEntry) != 0) {
        ret.error = TileIndexError::NoIndex;
        return ret;
    }
    if (size / sizeof(IndexEntry) > max_tiles) {
        ret.error = TileIndexError::TooManyTiles;
        return ret;
    }
    if (size > file.size() - block_size) {
        ret.error = TileIndexError::DamagedIndex;
        return ret;
    }
    std::vector<IndexEntry> entries(size / sizeof(IndexEntry));
    std::memcpy(entries.data(), file.data() + block_size, size);
    if ((ret.error = check_index(entries, block_size + size, file.size()))) return ret;

    ret.tiles.reserve(entries.size());
    for (const IndexEntry &entry : entries) {
        /* the text for the version doesn't end in a damaged header, so there has to be a 0 after it */
        struct {
            GraphTileHeader header;
            uint64_t end = 0;
        } copy;
        const std::span<const std::byte> data = file.subspan(static_cast<std::size_t>(entry.offset), entry.size);
        std::memcpy(static_cast<void *>(&copy.header), data.data(), sizeof(GraphTileHeader));
        if (copy.header.graphid().value != entry.id || copy.header.end_offset() != entry.size) {
            ret.error = TileIndexError::DamagedTile;
            return ret;
        }

        const std::string version = copy.header.version();
        if (ret.tiles.empty()) {
            ret.version = version;
            ret.dataset = copy.header.dataset_id();
            /* only the same major version has to be readable */
            if (!version.starts_with(std::to_string(VALHALLA_VERSION_MAJOR) + ".")) {
                ret.error = TileIndexError::OtherVersion;
                return ret;
            }
        }
        if (version != ret.version) {
            ret.error = TileIndexError::DamagedTile;
            return ret;
        }
        if (copy.header.dataset_id() != dataset.value_or(ret.dataset)) {
            ret.error = TileIndexError::OtherDataset;
            return ret;
        }
        ret.tiles.push_back({entry.id, data});
    }
    return ret;
}
